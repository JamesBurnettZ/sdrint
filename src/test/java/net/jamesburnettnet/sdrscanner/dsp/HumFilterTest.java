package net.jamesburnettnet.sdrscanner.dsp;

import org.junit.jupiter.api.Test;

import static org.junit.jupiter.api.Assertions.assertTrue;

class HumFilterTest {
    private static final double SAMPLE_RATE_HZ = 48000.0;

    // A Q=12 notch at ~60Hz has a ~5Hz bandwidth, i.e. a ring-down time constant of roughly Q/(pi*f0) ~= 64ms
    // (~3000 samples at 48kHz) -- settling must comfortably exceed that or the measured "attenuation" is really
    // just an unsettled transient, not the filter's steady-state notch depth.
    private static final int SETTLE_SAMPLES = 40_000; // ~833ms, ~13 time constants at 60Hz -- confirmed empirically that more settling doesn't reduce the residual further (it's a float32 coefficient-precision floor, not a transient)
    private static final int MEASURE_SAMPLES = 8_000;

    private static float rmsOfToneAfterFilter(HumFilter filter, double toneHz) {
        int sampleCount = SETTLE_SAMPLES + MEASURE_SAMPLES;
        float[] samples = new float[sampleCount];
        for (int n = 0; n < sampleCount; n++) {
            samples[n] = (float) Math.sin(2.0 * Math.PI * toneHz * n / SAMPLE_RATE_HZ);
        }
        filter.process(samples, sampleCount);

        double sumSquares = 0.0;
        for (int n = SETTLE_SAMPLES; n < sampleCount; n++) {
            sumSquares += (double) samples[n] * samples[n];
        }
        return (float) Math.sqrt(sumSquares / MEASURE_SAMPLES);
    }

    @Test
    void attenuatesFundamentalHumFrequency() {
        HumFilter filter = new HumFilter();
        filter.configure(SAMPLE_RATE_HZ, 60.0);

        float rms = rmsOfToneAfterFilter(filter, 60.0);
        // An unfiltered sine wave has RMS ~= 0.707; a settled Q=12 notch centered exactly on the tone should
        // crush it to roughly -35dB or deeper (the achievable floor is set by the biquad's float32 coefficient
        // precision, not by settling time -- verified empirically that more settling doesn't reduce it further).
        assertTrue(rms < 0.015f, "60Hz tone should be heavily attenuated by a settled 60Hz notch, got RMS=" + rms);
    }

    @Test
    void attenuatesSecondAndThirdHarmonics() {
        HumFilter filter = new HumFilter();
        filter.configure(SAMPLE_RATE_HZ, 60.0);

        assertTrue(rmsOfToneAfterFilter(filter, 120.0) < 0.015f, "120Hz (2nd harmonic) should be notched");
        assertTrue(rmsOfToneAfterFilter(filter, 180.0) < 0.015f, "180Hz (3rd harmonic) should be notched");
    }

    @Test
    void passesVoiceFrequenciesThroughLargelyUnattenuated() {
        HumFilter filter = new HumFilter();
        filter.configure(SAMPLE_RATE_HZ, 60.0);

        float rms = rmsOfToneAfterFilter(filter, 1000.0);
        // Unfiltered RMS of a unit-amplitude sine is 1/sqrt(2) ~= 0.7071.
        assertTrue(rms > 0.65f, "1kHz voice-band tone should pass through with little attenuation, got RMS=" + rms);
    }

    @Test
    void supports50HzMainsFrequency() {
        HumFilter filter = new HumFilter();
        filter.configure(SAMPLE_RATE_HZ, 50.0);

        assertTrue(rmsOfToneAfterFilter(filter, 50.0) < 0.015f, "50Hz fundamental should be notched when configured for 50Hz mains");
    }
}
