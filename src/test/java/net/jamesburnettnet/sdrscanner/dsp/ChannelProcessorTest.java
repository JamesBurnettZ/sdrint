package net.jamesburnettnet.sdrscanner.dsp;

import org.junit.jupiter.api.Test;

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertTrue;

/**
 * Synthetic-tone sanity check through the full mix-down -> two-stage-decimate -> demodulate chain, exercising
 * the same code path real IQ samples take. A pure complex-exponential "tone" at a known offset from the tuned
 * center has an exactly-predictable instantaneous frequency, so the FM/NFM discriminator's output can be checked
 * against a closed-form expected value instead of just eyeballing it.
 */
class ChannelProcessorTest {
    private static final long DEVICE_RATE = ChannelProcessor.DEVICE_SAMPLE_RATE_HZ;

    /** Generates {@code count} device-rate IQ samples of a pure tone at {@code toneHz} (a stand-in for a real RF signal). */
    private static void generateTone(float[] i, float[] q, int count, double toneHz) {
        double phaseInc = 2.0 * Math.PI * toneHz / DEVICE_RATE;
        double phase = 0.0;
        for (int n = 0; n < count; n++) {
            i[n] = (float) Math.cos(phase);
            q[n] = (float) Math.sin(phase);
            phase += phaseInc;
            if (phase > Math.PI) {
                phase -= 2.0 * Math.PI;
            }
        }
    }

    @Test
    void nfmRecoversToneOffsetAsInstantaneousFrequency() {
        float[] stage1Coeffs = ChannelProcessor.buildStage1Coeffs();
        ChannelProcessor processor = new ChannelProcessor(DEVICE_RATE, 0, Modulation.NFM, stage1Coeffs);

        int sampleCount = 50_000; // ~20.8ms at 2.4Msps, comfortably past the ~1000-sample filter settling time
        double toneHz = 2000.0; // well within NFM's 6.25kHz stage-2 cutoff
        float[] i = new float[sampleCount];
        float[] q = new float[sampleCount];
        generateTone(i, q, sampleCount, toneHz);

        GrowableFloatArray audio = new GrowableFloatArray(2000);
        processor.process(i, q, sampleCount, true, audio);

        assertTrue(audio.size() > 500, "expected on the order of 1000 audio samples (50000/50) out of 50000 device samples");

        // Average the tail (after filter settling) rather than a single sample, to smooth out any residual ripple.
        int start = audio.size() - 100;
        double sum = 0.0;
        for (int n = start; n < audio.size(); n++) {
            sum += audio.get(n);
        }
        double actual = sum / 100.0;

        // out = (2*pi*toneHz/48000 / pi) * NFM_GAIN(3.2)
        double expected = (2.0 * toneHz / 48000.0) * 3.2;
        assertEquals(expected, actual, 0.01, "NFM discriminator should recover the tone's exact offset frequency");
    }

    @Test
    void fmUsesLowerGainThanNfmForTheSameOffset() {
        float[] stage1Coeffs = ChannelProcessor.buildStage1Coeffs();
        ChannelProcessor nfm = new ChannelProcessor(DEVICE_RATE, 0, Modulation.NFM, stage1Coeffs);
        ChannelProcessor fm = new ChannelProcessor(DEVICE_RATE, 0, Modulation.FM, stage1Coeffs);

        int sampleCount = 50_000;
        double toneHz = 1000.0;
        float[] i = new float[sampleCount];
        float[] q = new float[sampleCount];
        generateTone(i, q, sampleCount, toneHz);

        GrowableFloatArray nfmAudio = new GrowableFloatArray(2000);
        nfm.process(i, q, sampleCount, true, nfmAudio);
        GrowableFloatArray fmAudio = new GrowableFloatArray(2000);
        fm.process(i, q, sampleCount, true, fmAudio);

        float nfmLast = nfmAudio.get(nfmAudio.size() - 1);
        float fmLast = fmAudio.get(fmAudio.size() - 1);

        // NFM_GAIN(3.2) / FM_GAIN(1.6) = 2.0 exactly.
        assertEquals(2.0, nfmLast / fmLast, 0.02, "NFM gain is exactly double FM gain for the same recovered frequency");
    }

    @Test
    void amClampsInitialSampleAtUnityGainThenDcRemovalConvergesTowardZero() {
        float[] stage1Coeffs = ChannelProcessor.buildStage1Coeffs();
        // Offset 0 = an unmodulated carrier at the tuned center: after mix-down its envelope is a constant 1.0.
        ChannelProcessor processor = new ChannelProcessor(DEVICE_RATE, 0, Modulation.AM, stage1Coeffs);

        int sampleCount = 100_000;
        float[] i = new float[sampleCount];
        float[] q = new float[sampleCount];
        generateTone(i, q, sampleCount, 0.0);

        GrowableFloatArray audio = new GrowableFloatArray(4000);
        processor.process(i, q, sampleCount, true, audio);

        // The FIR filters' magnitude response settles to ~1.0 within roughly a dozen stage-2 samples (a fast
        // step response), while AM_DC_ALPHA's tracker (starting at 0.0, alpha=0.01) takes ~100 samples to catch
        // up -- so somewhere in an early window, (mag - dc) * AM_GAIN(4.0) should clamp at the positive ceiling.
        float peak = 0f;
        int peakWindow = Math.min(500, audio.size());
        for (int n = 0; n < peakWindow; n++) {
            peak = Math.max(peak, audio.get(n));
        }
        assertEquals(1.0f, peak, 1e-3f, "AM gain(4x) on a near-unity-magnitude carrier should clamp at full scale before DC removal catches up");

        // A constant-envelope carrier has no AC content once the DC tracker converges, so the tail should settle
        // near zero.
        int start = audio.size() - 200;
        double sum = 0.0;
        for (int n = start; n < audio.size(); n++) {
            sum += Math.abs(audio.get(n));
        }
        double avgAbs = sum / 200.0;
        assertTrue(avgAbs < 0.05, "constant-envelope AM carrier should demodulate near zero once DC removal converges, got " + avgAbs);
    }
}
