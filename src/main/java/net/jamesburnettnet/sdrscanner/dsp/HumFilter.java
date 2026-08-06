package net.jamesburnettnet.sdrscanner.dsp;

/**
 * Cascaded IIR notch filter targeting AC mains hum (fundamental + 2nd/3rd
 * harmonics) in demodulated audio, ported from the C++ app's HumFilter --
 * a standard mitigation for hum coupled electrically into an SDR's front
 * end via USB power/ground loops, which shows up as a low tone riding
 * along with otherwise-clean audio regardless of which RF frequency is
 * tuned (i.e. not something the channelizer/demod math can fix, since it
 * isn't part of the received signal).
 */
public final class HumFilter {
    private static final double Q = 12.0;

    private final Biquad[] notches = {new Biquad(), new Biquad(), new Biquad()};

    /**
     * fundamentalHz is typically 60 (US/Canada) or 50 (most of the rest of the world); harmonics at 2x/3x are
     * notched too since rectified mains ripple is rarely a pure single tone.
     */
    public void configure(double sampleRateHz, double fundamentalHz) {
        for (int i = 0; i < notches.length; i++) {
            notches[i].design(sampleRateHz, fundamentalHz * (i + 1), Q);
        }
    }

    /** Filters {@code samples} in place. Assumes continuous, in-order calls for a single ongoing audio stream. */
    public void process(float[] samples, int count) {
        for (int n = 0; n < count; n++) {
            float v = samples[n];
            for (Biquad notch : notches) {
                v = notch.processSample(v);
            }
            samples[n] = v;
        }
    }

    /** Clears the filter's internal state (delay lines); call when starting a new, unrelated audio stream. */
    public void reset() {
        for (Biquad notch : notches) {
            notch.reset();
        }
    }

    private static final class Biquad {
        float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
        float z1 = 0.0f, z2 = 0.0f; // Direct Form II transposed state

        void design(double sampleRateHz, double notchHz, double q) {
            double w0 = 2.0 * Math.PI * notchHz / sampleRateHz;
            double alpha = Math.sin(w0) / (2.0 * q);
            double cosw0 = Math.cos(w0);

            double a0 = 1.0 + alpha;
            b0 = (float) (1.0 / a0);
            b1 = (float) (-2.0 * cosw0 / a0);
            b2 = (float) (1.0 / a0);
            a1 = (float) (-2.0 * cosw0 / a0);
            a2 = (float) ((1.0 - alpha) / a0);
        }

        float processSample(float x) {
            float y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }

        void reset() {
            z1 = 0.0f;
            z2 = 0.0f;
        }
    }
}
