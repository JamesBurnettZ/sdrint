package net.jamesburnettnet.sdrscanner.ui;

import java.awt.Color;

/**
 * Static color palette shared by the custom-painted widgets, matching the
 * C++ app's hardcoded QColor constants exactly (see LcdPanel.cpp,
 * SignalStripChart.cpp, DeviceBar.cpp) -- this project deliberately keeps
 * the same dark "physical scanner" look rather than a theme-driven one.
 */
final class UiColors {
    private UiColors() {
    }

    static final Color STATUS_IDLE_GRAY = new Color(120, 120, 120);
    static final Color STATUS_SCANNING_GREEN = new Color(70, 220, 120);
    static final Color STATUS_HOLDING_AMBER = new Color(255, 190, 40);
    static final Color STATUS_EXPLORING_BLUE = new Color(90, 190, 255);

    static final Color BEZEL_TOP = new Color(40, 42, 46);
    static final Color BEZEL_BOTTOM = new Color(20, 21, 24);
    static final Color SCREEN_BG = new Color(8, 14, 10);

    static final Color GROUP_TEXT = new Color(90, 140, 110);
    static final Color FREQ_TEXT_CONNECTED = new Color(140, 255, 170);
    static final Color FREQ_TEXT_DISCONNECTED = new Color(70, 90, 78);
    static final Color LABEL_TEXT = new Color(170, 220, 190);
    static final Color DB_TEXT = new Color(120, 160, 140);

    static final Color METER_TRACK = new Color(0, 0, 0, 120);
    static final Color METER_GREEN = new Color(70, 220, 120);
    static final Color METER_YELLOW = new Color(230, 210, 60);
    static final Color METER_RED = new Color(230, 70, 60);
    static final Color METER_CLOSED = new Color(60, 110, 80);

    static final Color CHART_THRESHOLD_LINE = new Color(150, 130, 60, 180);
    static final Color CHART_FILL_TOP = new Color(70, 190, 140, 70);
    static final Color CHART_FILL_BOTTOM = new Color(70, 190, 140, 5);
    static final Color CHART_TRACE_OPEN = new Color(90, 235, 140);
    static final Color CHART_TRACE_CLOSED = new Color(80, 130, 110);
    static final Color CHART_DB_TEXT_OPEN = FREQ_TEXT_CONNECTED;
    static final Color CHART_DB_TEXT_CLOSED = DB_TEXT;
    static final Color CHART_NO_SIGNAL_TEXT = FREQ_TEXT_DISCONNECTED;

    static final Color DEVICE_STATUS_DISCONNECTED = new Color(0xB0, 0x40, 0x40);
    static final Color DEVICE_STATUS_CONNECTED = new Color(0x2F, 0x9E, 0x44);

    static final Color ACTIVE_ROW_HIGHLIGHT = new Color(60, 130, 80);

    /** Matches Qt's QColor::darker(factor): converts to HSB and divides brightness by factor/100. */
    static Color darker(Color c, int factor) {
        float[] hsb = Color.RGBtoHSB(c.getRed(), c.getGreen(), c.getBlue(), null);
        float brightness = Math.max(0f, Math.min(1f, hsb[2] * 100f / factor));
        return new Color(Color.HSBtoRGB(hsb[0], hsb[1], brightness));
    }

    static Color statusColor(net.jamesburnettnet.sdrscanner.scan.EngineMode mode, boolean deviceConnected) {
        if (!deviceConnected) {
            return STATUS_IDLE_GRAY;
        }
        return switch (mode) {
            case IDLE -> STATUS_IDLE_GRAY;
            case SCANNING -> STATUS_SCANNING_GREEN;
            case HOLDING -> STATUS_HOLDING_AMBER;
            case EXPLORING -> STATUS_EXPLORING_BLUE;
        };
    }

    static String statusText(net.jamesburnettnet.sdrscanner.scan.EngineMode mode, boolean deviceConnected) {
        if (!deviceConnected) {
            return "NO DEVICE";
        }
        return switch (mode) {
            case IDLE -> "IDLE";
            case SCANNING -> "SCAN";
            case HOLDING -> "HOLD";
            case EXPLORING -> "EXPLORE";
        };
    }
}
