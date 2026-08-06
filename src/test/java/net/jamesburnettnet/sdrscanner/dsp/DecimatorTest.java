package net.jamesburnettnet.sdrscanner.dsp;

import org.junit.jupiter.api.Test;

import static org.junit.jupiter.api.Assertions.assertEquals;

class DecimatorTest {
    @Test
    void outputCountMatchesDecimationRatio() {
        float[] coeffs = FirDesign.lowpass(21, 0.2);
        Decimator decimator = new Decimator(coeffs, 5);

        int inputCount = 1000;
        float[] i = new float[inputCount];
        float[] q = new float[inputCount];

        ComplexBuffer out = new ComplexBuffer(inputCount / 5 + 1);
        decimator.process(i, q, 0, inputCount, out);

        assertEquals(inputCount / 5, out.size(), "decimate-by-5 over 1000 samples must produce exactly 200 outputs");
    }

    @Test
    void passesDcThroughAtUnityGain() {
        float[] coeffs = FirDesign.lowpass(41, 0.3);
        Decimator decimator = new Decimator(coeffs, 4);

        // DC input (constant 1.0 + 0j) settles to a DC output at unity gain once the filter's history is full.
        int inputCount = 2000;
        float[] i = new float[inputCount];
        float[] q = new float[inputCount];
        for (int n = 0; n < inputCount; n++) {
            i[n] = 1.0f;
            q[n] = 0.0f;
        }

        ComplexBuffer out = new ComplexBuffer(inputCount / 4 + 1);
        decimator.process(i, q, 0, inputCount, out);

        int last = out.size() - 1;
        assertEquals(1.0f, out.i(last), 1e-3f, "DC input should settle to unity-gain DC output");
        assertEquals(0.0f, out.q(last), 1e-3f);
    }

    @Test
    void resetClearsHistory() {
        float[] coeffs = FirDesign.lowpass(11, 0.3);
        Decimator decimator = new Decimator(coeffs, 2);

        float[] i = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1};
        float[] q = new float[10];
        ComplexBuffer out = new ComplexBuffer(8);
        decimator.process(i, q, 0, 10, out);

        decimator.reset();

        float[] zeros = new float[10];
        ComplexBuffer afterReset = new ComplexBuffer(8);
        decimator.process(zeros, zeros, 0, 10, afterReset);

        for (int n = 0; n < afterReset.size(); n++) {
            assertEquals(0.0f, afterReset.i(n), 1e-6f, "history must be zeroed after reset()");
        }
    }
}
