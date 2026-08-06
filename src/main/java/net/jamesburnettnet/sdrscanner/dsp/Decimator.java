package net.jamesburnettnet.sdrscanner.dsp;

import java.util.Arrays;

/**
 * Streaming FIR low-pass filter + integer decimator for complex baseband
 * samples, ported from the C++ app's Decimator. Coefficients are shared
 * (passed by reference) since many channels in a group reuse the same
 * filter design; history is per-instance so each channel keeps continuity
 * across processing blocks.
 */
public final class Decimator {
    private final float[] coeffs;
    private final int decimation;
    private final float[] historyI;
    private final float[] historyQ;
    private int historyPos;
    private int samplesSinceOutput;

    public Decimator(float[] coeffs, int decimation) {
        this.coeffs = coeffs;
        this.decimation = decimation > 0 ? decimation : 1;
        this.historyI = new float[coeffs.length];
        this.historyQ = new float[coeffs.length];
    }

    public void reset() {
        Arrays.fill(historyI, 0f);
        Arrays.fill(historyQ, 0f);
        historyPos = 0;
        samplesSinceOutput = 0;
    }

    public int decimation() {
        return decimation;
    }

    /** Filters + decimates {@code count} samples starting at {@code inOffset}, appending results to {@code out}. */
    public void process(float[] inI, float[] inQ, int inOffset, int count, ComplexBuffer out) {
        int taps = coeffs.length;
        if (taps == 0) {
            return;
        }

        for (int n = 0; n < count; n++) {
            historyI[historyPos] = inI[inOffset + n];
            historyQ[historyPos] = inQ[inOffset + n];
            historyPos = (historyPos + 1) % taps;

            samplesSinceOutput++;
            if (samplesSinceOutput < decimation) {
                continue;
            }
            samplesSinceOutput = 0;

            // Dot product of coefficients with history, oldest-to-newest. historyPos currently points at the
            // oldest remaining sample (the slot about to be overwritten next). For a symmetric filter (as all
            // filters in this app are) the convolution direction doesn't affect the result.
            float accI = 0f;
            float accQ = 0f;
            int idx = historyPos;
            for (int t = 0; t < taps; t++) {
                float c = coeffs[t];
                accI += historyI[idx] * c;
                accQ += historyQ[idx] * c;
                idx = (idx + 1) % taps;
            }
            out.append(accI, accQ);
        }
    }
}
