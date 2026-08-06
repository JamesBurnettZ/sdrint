package net.jamesburnettnet.sdrscanner.ui;

import java.awt.Color;
import java.awt.Dimension;
import java.awt.Font;
import java.awt.FontMetrics;
import java.awt.Graphics;
import java.awt.Graphics2D;
import java.awt.LinearGradientPaint;
import java.awt.RenderingHints;
import java.awt.geom.Rectangle2D;
import java.awt.geom.RoundRectangle2D;

import javax.swing.JPanel;
import javax.swing.Timer;

import net.jamesburnettnet.sdrscanner.scan.ScannerSnapshot;
import net.jamesburnettnet.sdrscanner.scan.ScannerStateHolder;

/**
 * Main instrument readout: dark bezel, inset "glass" screen, status pill,
 * big monospace frequency readout, label/mode line, and a signal-strength
 * meter bar. Ported pixel-for-pixel from the C++ app's LcdPanel (QPainter)
 * onto Swing's Graphics2D.
 *
 * <p>Purely a renderer: polls a {@link ScannerStateHolder} on its own
 * Swing {@link Timer} and paints the latest snapshot, deliberately
 * decoupled from the scan engine's thread so a slow/expensive repaint can
 * never back-pressure the actual scanning/demod work.
 */
public final class LcdPanel extends JPanel {
    private static final int REFRESH_MS = 33; // ~30fps, independent of scan-thread rate

    private ScannerStateHolder stateHolder;
    private ScannerSnapshot last = ScannerSnapshot.idle(false);

    public LcdPanel() {
        setOpaque(true);
        setBackground(Color.BLACK);
        setMinimumSize(new Dimension(420, 200));
        setPreferredSize(new Dimension(480, 220));

        Timer refreshTimer = new Timer(REFRESH_MS, e -> {
            if (stateHolder != null) {
                ScannerSnapshot current = stateHolder.read();
                if (current.updateCounter() != last.updateCounter()) {
                    last = current;
                    repaint();
                }
            }
        });
        refreshTimer.start();
    }

    public void setStateHolder(ScannerStateHolder holder) {
        this.stateHolder = holder;
    }

    @Override
    protected void paintComponent(Graphics g) {
        super.paintComponent(g);
        Graphics2D g2 = (Graphics2D) g.create();
        try {
            g2.setRenderingHint(RenderingHints.KEY_ANTIALIASING, RenderingHints.VALUE_ANTIALIAS_ON);
            paintLcd(g2);
        } finally {
            g2.dispose();
        }
    }

    private void paintLcd(Graphics2D g2) {
        Rectangle2D r = new Rectangle2D.Double(1, 1, getWidth() - 2, getHeight() - 2);

        // Panel background: dark bezel with an inset "glass" screen.
        LinearGradientPaint bezel = new LinearGradientPaint((float) r.getX(), (float) r.getY(), (float) r.getX(),
                (float) r.getMaxY(), new float[] {0f, 1f}, new Color[] {UiColors.BEZEL_TOP, UiColors.BEZEL_BOTTOM});
        g2.setPaint(bezel);
        g2.fill(new RoundRectangle2D.Double(r.getX(), r.getY(), r.getWidth(), r.getHeight(), 10, 10));

        Rectangle2D screen = inset(r, 10);
        g2.setColor(UiColors.SCREEN_BG);
        g2.fill(new RoundRectangle2D.Double(screen.getX(), screen.getY(), screen.getWidth(), screen.getHeight(), 6, 6));

        Color accent = UiColors.statusColor(last.mode(), last.deviceConnected());

        // Status pill, top-right.
        String status = UiColors.statusText(last.mode(), last.deviceConnected());
        Font statusFont = getFont().deriveFont(Font.BOLD, 10f);
        g2.setFont(statusFont);
        FontMetrics sfm = g2.getFontMetrics();
        int pillW = sfm.stringWidth(status) + 20;
        Rectangle2D pillRect = new Rectangle2D.Double(screen.getMaxX() - pillW - 10, screen.getY() + 10, pillW, 22);
        g2.setColor(UiColors.darker(accent, 160));
        g2.fill(new RoundRectangle2D.Double(pillRect.getX(), pillRect.getY(), pillRect.getWidth(), pillRect.getHeight(), 11, 11));
        g2.setColor(accent);
        g2.draw(new RoundRectangle2D.Double(pillRect.getX(), pillRect.getY(), pillRect.getWidth(), pillRect.getHeight(), 11, 11));
        drawCentered(g2, status, pillRect);

        // Group/channel progress, top-left.
        Font smallFont = getFont().deriveFont(9f);
        g2.setFont(smallFont);
        g2.setColor(UiColors.GROUP_TEXT);
        String groupText = last.groupCount() > 0
                ? String.format("GROUP %d/%d  CH %d/%d", last.groupIndex() + 1, last.groupCount(),
                        last.channelIndex() + 1, last.channelCount())
                : "";
        drawLeftVCenter(g2, groupText, new Rectangle2D.Double(screen.getX() + 14, screen.getY() + 8, screen.getWidth() - 100, 20));

        // Big frequency readout.
        Font freqFont = new Font(Font.MONOSPACED, Font.BOLD, 34);
        g2.setFont(freqFont);
        Color digitColor = last.deviceConnected() ? UiColors.FREQ_TEXT_CONNECTED : UiColors.FREQ_TEXT_DISCONNECTED;
        g2.setColor(digitColor);
        String freqStr = last.deviceConnected() && last.currentFreqHz() > 0
                ? String.format("%.4f MHz", last.currentFreqHz() / 1_000_000.0)
                : "--.---- MHz";
        drawLeftVCenter(g2, freqStr, new Rectangle2D.Double(screen.getX() + 10, screen.getY() + 34, screen.getWidth() - 20, 56));

        // Label + mode line.
        Font labelFont = getFont().deriveFont(13f);
        g2.setFont(labelFont);
        g2.setColor(UiColors.LABEL_TEXT);
        String modeStr = last.currentModulation().toString();
        String labelLine = (last.currentLabel() == null || last.currentLabel().isEmpty() ? "(unlabeled)" : last.currentLabel())
                + "   [" + modeStr + "]";
        drawLeftVCenter(g2, labelLine, new Rectangle2D.Double(screen.getX() + 12, screen.getY() + 92, screen.getWidth() - 24, 24));

        // Signal meter bar.
        double meterFloor = -100.0;
        double meterCeil = -10.0;
        double frac = (last.signalDb() - meterFloor) / (meterCeil - meterFloor);
        frac = Math.max(0.0, Math.min(1.0, frac));

        Rectangle2D meterRect = new Rectangle2D.Double(screen.getX() + 12, screen.getMaxY() - 34, screen.getWidth() - 24, 14);
        g2.setColor(UiColors.METER_TRACK);
        g2.fill(new RoundRectangle2D.Double(meterRect.getX(), meterRect.getY(), meterRect.getWidth(), meterRect.getHeight(), 4, 4));

        Rectangle2D fillRect = new Rectangle2D.Double(meterRect.getX(), meterRect.getY(), meterRect.getWidth() * frac, meterRect.getHeight());
        if (fillRect.getWidth() > 0) {
            if (last.squelchOpen()) {
                LinearGradientPaint meterGrad = new LinearGradientPaint((float) fillRect.getX(), (float) fillRect.getY(),
                        (float) fillRect.getMaxX(), (float) fillRect.getY(), new float[] {0f, 0.75f, 1f},
                        new Color[] {UiColors.METER_GREEN, UiColors.METER_YELLOW, UiColors.METER_RED});
                g2.setPaint(meterGrad);
            } else {
                g2.setColor(UiColors.METER_CLOSED);
            }
            g2.fill(new RoundRectangle2D.Double(fillRect.getX(), fillRect.getY(), fillRect.getWidth(), fillRect.getHeight(), 4, 4));
        }

        Font dbFont = getFont().deriveFont(8f);
        g2.setFont(dbFont);
        g2.setColor(UiColors.DB_TEXT);
        String dbStr = last.deviceConnected() ? String.format("%.1f dBFS", last.signalDb()) : "";
        drawLeftVCenter(g2, dbStr, new Rectangle2D.Double(screen.getX() + 12, screen.getMaxY() - 52, screen.getWidth() - 24, 16));
    }

    private static Rectangle2D inset(Rectangle2D r, double amount) {
        return new Rectangle2D.Double(r.getX() + amount, r.getY() + amount, r.getWidth() - 2 * amount, r.getHeight() - 2 * amount);
    }

    private static void drawCentered(Graphics2D g2, String text, Rectangle2D bounds) {
        FontMetrics fm = g2.getFontMetrics();
        int x = (int) (bounds.getX() + (bounds.getWidth() - fm.stringWidth(text)) / 2.0);
        int y = (int) (bounds.getY() + (bounds.getHeight() + fm.getAscent() - fm.getDescent()) / 2.0);
        g2.drawString(text, x, y);
    }

    private static void drawLeftVCenter(Graphics2D g2, String text, Rectangle2D bounds) {
        if (text == null || text.isEmpty()) {
            return;
        }
        FontMetrics fm = g2.getFontMetrics();
        int x = (int) bounds.getX();
        int y = (int) (bounds.getY() + (bounds.getHeight() + fm.getAscent() - fm.getDescent()) / 2.0);
        g2.drawString(text, x, y);
    }
}
