package net.jamesburnettnet.sdrscanner.dsp;

import org.junit.jupiter.api.Test;

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertTrue;

class FirDesignTest {
    @Test
    void unityDcGain() {
        float[] taps = FirDesign.lowpass(81, 0.2);
        double sum = 0.0;
        for (float t : taps) {
            sum += t;
        }
        assertEquals(1.0, sum, 1e-4, "lowpass filter taps must sum to unity for 0dB DC gain");
    }

    @Test
    void forcesOddTapCount() {
        assertEquals(81, FirDesign.lowpass(80, 0.2).length, "even tap counts must be bumped to the next odd count");
        assertEquals(81, FirDesign.lowpass(81, 0.2).length);
    }

    @Test
    void isSymmetric() {
        float[] taps = FirDesign.lowpass(41, 0.3);
        int n = taps.length;
        for (int i = 0; i < n / 2; i++) {
            assertEquals(taps[i], taps[n - 1 - i], 1e-6f, "Hamming-windowed-sinc filter must be linear-phase (symmetric)");
        }
    }

    @Test
    void centerTapIsLargestForLowpass() {
        float[] taps = FirDesign.lowpass(41, 0.2);
        int center = taps.length / 2;
        for (int i = 0; i < taps.length; i++) {
            if (i != center) {
                assertTrue(taps[center] >= taps[i], "center tap should be the largest for a lowpass sinc filter");
            }
        }
    }
}
