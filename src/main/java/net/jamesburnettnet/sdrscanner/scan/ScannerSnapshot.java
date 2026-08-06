package net.jamesburnettnet.sdrscanner.scan;

import java.util.UUID;

import net.jamesburnettnet.sdrscanner.dsp.Modulation;

/**
 * Lightweight, cheap-to-copy snapshot of what the scan engine is currently
 * doing. Published frequently by the (high-rate) USB streaming callback and
 * read at a throttled rate by the UI's LCD repaint timer, so the LCD never
 * blocks or paces the actual scanning/demod work. Ported from the C++ app's
 * ScannerSnapshot.
 */
public record ScannerSnapshot(
        EngineMode mode,
        boolean deviceConnected,
        String deviceName,
        long currentFreqHz,
        String currentLabel,
        Modulation currentModulation,
        /** Non-null only while actively holding on a transmission (HOLDING mode); highlights the corresponding
         * frequency-table row. Deliberately not set while idle-scanning/display-cursor rotating, since that's
         * cosmetic, not a real "active call". */
        UUID activeFrequencyId,
        /** Last measured power, dBFS. */
        double signalDb,
        double squelchThresholdDb,
        boolean squelchOpen,
        int groupIndex,
        int groupCount,
        int channelIndex,
        int channelCount,
        /** Increments on every publish; lets the UI detect staleness. */
        long updateCounter) {

    public static ScannerSnapshot idle(boolean deviceConnected) {
        return new ScannerSnapshot(EngineMode.IDLE, deviceConnected, "", 0, "", Modulation.NFM, null, -120.0, -50.0,
                false, 0, 0, 0, 0, 0);
    }
}
