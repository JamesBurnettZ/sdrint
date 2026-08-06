package net.jamesburnettnet.sdrscanner.dsp;

/**
 * Windowed-sinc low-pass FIR filter design, ported line-for-line from the
 * C++ app's FirDesign.cpp. Small, dependency-free replacement for a full DSP
 * library since the scan engine only ever needs simple low-pass
 * channel/decimation filters.
 */
public final class FirDesign {
    private FirDesign() {
    }

    /**
     * Designs a Hamming-windowed-sinc low-pass filter.
     *
     * @param numTaps           forced to the next odd value for a symmetric linear-phase filter.
     * @param cutoffNormalized  cutoff frequency divided by (sampleRate / 2), i.e. in the range (0, 1).
     */
    public static float[] lowpass(int numTaps, double cutoffNormalized) {
        if (numTaps < 3) {
            numTaps = 3;
        }
        if (numTaps % 2 == 0) {
            numTaps += 1;
        }

        if (cutoffNormalized <= 0.0) {
            cutoffNormalized = 0.001;
        }
        if (cutoffNormalized >= 1.0) {
            cutoffNormalized = 0.999;
        }

        float[] taps = new float[numTaps];
        int m = numTaps - 1;
        double fc = cutoffNormalized;

        double sum = 0.0;
        for (int n = 0; n < numTaps; n++) {
            double sampleOffset = n - m / 2.0;
            double h;
            if (Math.abs(sampleOffset) < 1e-9) {
                h = fc;
            } else {
                h = fc * Math.sin(Math.PI * fc * sampleOffset) / (Math.PI * fc * sampleOffset);
            }
            double w = 0.54 - 0.46 * Math.cos(2.0 * Math.PI * n / m);
            h *= w;
            taps[n] = (float) h;
            sum += h;
        }

        if (sum != 0.0) {
            for (int n = 0; n < numTaps; n++) {
                taps[n] = (float) (taps[n] / sum);
            }
        }

        return taps;
    }
}
