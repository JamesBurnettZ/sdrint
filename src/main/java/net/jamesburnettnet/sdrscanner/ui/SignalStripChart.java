package net.jamesburnettnet.sdrscanner.ui;

import java.awt.BasicStroke;
import java.awt.Color;
import java.awt.Dimension;
import java.awt.Font;
import java.awt.Graphics;
import java.awt.Graphics2D;
import java.awt.LinearGradientPaint;
import java.awt.RenderingHints;
import java.awt.geom.GeneralPath;
import java.awt.geom.Line2D;
import java.awt.geom.Rectangle2D;
import java.awt.geom.RoundRectangle2D;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Deque;
import java.util.List;

import javax.swing.JPanel;
import javax.swing.Timer;

import net.jamesburnettnet.sdrscanner.scan.ScannerSnapshot;
import net.jamesburnettnet.sdrscanner.scan.ScannerStateHolder;

/**
 * A scrolling signal-strength-over-time strip chart -- like the level
 * trace on a real scanner/SDR panel, not a waterfall/spectrum display.
 * Complements LcdPanel's instantaneous bar meter by showing recent
 * history. Ported pixel-for-pixel from the C++ app's SignalStripChart.
 *
 * <p>Same decoupling as LcdPanel: polls {@link ScannerStateHolder} on its
 * own fixed-rate Swing {@link Timer}, independent of the scan thread, so
 * a slow repaint can never back-pressure scanning, and the chart shows
 * flat stretches when nothing changes rather than an event log.
 */
public final class SignalStripChart extends JPanel {
    private static final double FLOOR_DB = -100.0;
    private static final double CEIL_DB = -10.0;
    private static final int TICK_MS = 33; // ~30fps
    private static final int MAX_SAMPLES = 150; // ~5s of history at the timer's tick rate

    private record Sample(double db, double thresholdDb, boolean squelchOpen, boolean deviceConnected) {
    }

    private ScannerStateHolder stateHolder;
    private final Deque<Sample> history = new ArrayDeque<>(MAX_SAMPLES);

    public SignalStripChart() {
        setOpaque(true);
        setBackground(Color.BLACK);
        setMinimumSize(new Dimension(200, 70));
        setPreferredSize(new Dimension(420, 100));

        Timer tickTimer = new Timer(TICK_MS, e -> {
            Sample s;
            if (stateHolder != null) {
                ScannerSnapshot snap = stateHolder.read();
                s = new Sample(snap.signalDb(), snap.squelchThresholdDb(), snap.squelchOpen(), snap.deviceConnected());
            } else {
                s = new Sample(-120.0, -50.0, false, false);
            }
            history.addLast(s);
            while (history.size() > MAX_SAMPLES) {
                history.removeFirst();
            }
            repaint();
        });
        tickTimer.start();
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
            paintChart(g2);
        } finally {
            g2.dispose();
        }
    }

    private void paintChart(Graphics2D g2) {
        Rectangle2D r = new Rectangle2D.Double(1, 1, getWidth() - 2, getHeight() - 2);
        g2.setColor(UiColors.SCREEN_BG);
        g2.fill(new RoundRectangle2D.Double(r.getX(), r.getY(), r.getWidth(), r.getHeight(), 6, 6));

        Rectangle2D plot = new Rectangle2D.Double(r.getX() + 8, r.getY() + 8, r.getWidth() - 16, r.getHeight() - 16);
        if (plot.getWidth() <= 1 || plot.getHeight() <= 1) {
            return;
        }

        List<Sample> samples = new ArrayList<>(history);
        boolean connected = !samples.isEmpty() && samples.get(samples.size() - 1).deviceConnected();

        if (!connected) {
            g2.setColor(UiColors.CHART_NO_SIGNAL_TEXT);
            g2.setFont(getFont().deriveFont(10f));
            drawCentered(g2, "NO SIGNAL", plot);
            return;
        }

        double yFloor = plot.getMaxY();
        double yHeight = plot.getHeight();

        // Squelch threshold reference line.
        if (!samples.isEmpty()) {
            double threshY = yFor(samples.get(samples.size() - 1).thresholdDb(), yFloor, yHeight);
            g2.setColor(UiColors.CHART_THRESHOLD_LINE);
            g2.setStroke(new BasicStroke(1.0f, BasicStroke.CAP_BUTT, BasicStroke.JOIN_MITER, 1f,
                    new float[] {4f, 3f}, 0f));
            g2.draw(new Line2D.Double(plot.getX(), threshY, plot.getMaxX(), threshY));
        }

        if (samples.size() < 2) {
            return;
        }

        int n = samples.size();
        double pixelsPerSample = plot.getWidth() / (double) MAX_SAMPLES;

        // Filled area under the curve, for visual weight.
        GeneralPath fillPath = new GeneralPath();
        fillPath.moveTo(xFor(0, n, plot, pixelsPerSample), yFloor);
        for (int i = 0; i < n; i++) {
            fillPath.lineTo(xFor(i, n, plot, pixelsPerSample), yFor(samples.get(i).db(), yFloor, yHeight));
        }
        fillPath.lineTo(xFor(n - 1, n, plot, pixelsPerSample), yFloor);
        fillPath.closePath();

        LinearGradientPaint fillGrad = new LinearGradientPaint(0, (float) plot.getY(), 0, (float) plot.getMaxY(),
                new float[] {0f, 1f}, new Color[] {UiColors.CHART_FILL_TOP, UiColors.CHART_FILL_BOTTOM});
        g2.setPaint(fillGrad);
        g2.fill(fillPath);

        // Trace line, colored per-segment by whether squelch was open then -- bright green bursts show clearly
        // against the dim idle trace.
        for (int i = 1; i < n; i++) {
            boolean open = samples.get(i).squelchOpen();
            g2.setColor(open ? UiColors.CHART_TRACE_OPEN : UiColors.CHART_TRACE_CLOSED);
            g2.setStroke(new BasicStroke(open ? 2.0f : 1.3f));
            g2.draw(new Line2D.Double(xFor(i - 1, n, plot, pixelsPerSample), yFor(samples.get(i - 1).db(), yFloor, yHeight),
                    xFor(i, n, plot, pixelsPerSample), yFor(samples.get(i).db(), yFloor, yHeight)));
        }

        // Current level readout, top-left.
        Sample latest = samples.get(n - 1);
        g2.setFont(getFont().deriveFont(Font.BOLD, 9f));
        g2.setColor(latest.squelchOpen() ? UiColors.CHART_DB_TEXT_OPEN : UiColors.CHART_DB_TEXT_CLOSED);
        String dbStr = String.format("%.1f dBFS", latest.db());
        drawLeftVCenter(g2, dbStr, new Rectangle2D.Double(plot.getX(), plot.getY() - 2, 140, 16));
    }

    private static double yFor(double db, double bottom, double plotHeight) {
        double frac = (db - FLOOR_DB) / (CEIL_DB - FLOOR_DB);
        frac = Math.max(0.0, Math.min(1.0, frac));
        return bottom - frac * plotHeight;
    }

    private static double xFor(int i, int n, Rectangle2D plot, double pixelsPerSample) {
        return plot.getMaxX() - (n - 1 - i) * pixelsPerSample;
    }

    private static void drawCentered(Graphics2D g2, String text, Rectangle2D bounds) {
        java.awt.FontMetrics fm = g2.getFontMetrics();
        int x = (int) (bounds.getX() + (bounds.getWidth() - fm.stringWidth(text)) / 2.0);
        int y = (int) (bounds.getY() + (bounds.getHeight() + fm.getAscent() - fm.getDescent()) / 2.0);
        g2.drawString(text, x, y);
    }

    private static void drawLeftVCenter(Graphics2D g2, String text, Rectangle2D bounds) {
        java.awt.FontMetrics fm = g2.getFontMetrics();
        int x = (int) bounds.getX();
        int y = (int) (bounds.getY() + (bounds.getHeight() + fm.getAscent() - fm.getDescent()) / 2.0);
        g2.drawString(text, x, y);
    }
}
