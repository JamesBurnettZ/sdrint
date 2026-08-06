package net.jamesburnettnet.sdrscanner.model;

import java.util.UUID;

import net.jamesburnettnet.sdrscanner.dsp.Modulation;

/**
 * A single scannable frequency entry, as the user would enter on a
 * traditional handheld/base scanner: a frequency, a label, a mode, and an
 * optional squelch setting. Ported from the C++ app's Frequency struct.
 * JSON persistence (frequencies.json) is added alongside FrequencyListStore.
 */
public final class Frequency {
    private UUID id = UUID.randomUUID();
    private String label = "";
    /** Center frequency in Hz. */
    private long hz;
    private Modulation modulation = Modulation.NFM;
    private boolean enabled = true;

    /** When true, the scan engine derives a squelch threshold from the measured noise floor. */
    private boolean autoSquelch = true;
    /** Absolute power threshold in dBFS (roughly -100..0), used when autoSquelch is false. */
    private double squelchDb = -50.0;

    public Frequency() {
    }

    public UUID getId() {
        return id;
    }

    public void setId(UUID id) {
        this.id = id != null ? id : UUID.randomUUID();
    }

    public String getLabel() {
        return label;
    }

    public void setLabel(String label) {
        this.label = label != null ? label : "";
    }

    public long getHz() {
        return hz;
    }

    public void setHz(long hz) {
        this.hz = hz;
    }

    public Modulation getModulation() {
        return modulation;
    }

    public void setModulation(Modulation modulation) {
        this.modulation = modulation != null ? modulation : Modulation.NFM;
    }

    public boolean isEnabled() {
        return enabled;
    }

    public void setEnabled(boolean enabled) {
        this.enabled = enabled;
    }

    public boolean isAutoSquelch() {
        return autoSquelch;
    }

    public void setAutoSquelch(boolean autoSquelch) {
        this.autoSquelch = autoSquelch;
    }

    public double getSquelchDb() {
        return squelchDb;
    }

    public void setSquelchDb(double squelchDb) {
        this.squelchDb = squelchDb;
    }

    public double mhz() {
        return hz / 1_000_000.0;
    }

    public void setMhz(double mhz) {
        hz = (long) (mhz * 1_000_000.0 + (mhz >= 0 ? 0.5 : -0.5));
    }
}
