package net.jamesburnettnet.sdrscanner.dsp;

/**
 * Per-channel DSP chain: NCO mix down from the group's wideband capture,
 * two-stage decimate to 48kHz, measure power for squelch, and (optionally)
 * demodulate to audio. One instance exists per scanned frequency that is
 * currently a member of the active capture group. Ported line-for-line
 * from the C++ app's ChannelProcessor.
 */
public final class ChannelProcessor {
    /** Device capture rate this whole DSP chain assumes (matches the RTL2832's fixed 2.4Msps rate). */
    public static final long DEVICE_SAMPLE_RATE_HZ = 2_400_000L;

    private static final int STAGE1_DECIMATION = 10;
    private static final int STAGE2_DECIMATION = 5;
    private static final double STAGE1_RATE_HZ = DEVICE_SAMPLE_RATE_HZ / (double) STAGE1_DECIMATION; // 240kHz

    private static final int STAGE1_TAPS = 81;
    private static final double STAGE1_CUTOFF_HZ = 100_000.0;

    private static final float NFM_GAIN = 3.2f;
    private static final float FM_GAIN = 1.6f;
    private static final float AM_GAIN = 4.0f;
    private static final float AM_DC_ALPHA = 0.01f;

    /**
     * Shared first-decimation-stage filter design (same for every channel regardless of offset/modulation).
     * Callers that build multiple ChannelProcessors (ScanEngine, SquelchCalibrator) should build this once and
     * pass it to every instance.
     */
    public static float[] buildStage1Coeffs() {
        return FirDesign.lowpass(STAGE1_TAPS, STAGE1_CUTOFF_HZ / (DEVICE_SAMPLE_RATE_HZ / 2.0));
    }

    private static float[] stage2CoeffsForMode(Modulation modulation) {
        // Cutoff expressed as a fraction of stage2's Nyquist (STAGE1_RATE_HZ/2 = 120kHz).
        double cutoffHz = switch (modulation) {
            case NFM -> 6250.0; // ~12.5kHz channel
            case FM -> 20000.0; // wideband, best effort at this rate
            case AM -> 5000.0;
        };
        double nyquist = STAGE1_RATE_HZ / 2.0;
        return FirDesign.lowpass(103, cutoffHz / nyquist);
    }

    private final long deviceSampleRateHz;
    private final long offsetHz;
    private Modulation modulation;

    private double ncoPhase;
    private double ncoDeltaPhase;

    private Decimator stage1;
    private Decimator stage2;

    private final Squelch squelch = new Squelch();
    private double lastPowerDb = -120.0;

    private float prevI;
    private float prevQ;
    private float amDc;

    private final ComplexBuffer mixBuf = new ComplexBuffer(4096);
    private final ComplexBuffer stage1Buf = new ComplexBuffer(1024);
    private final ComplexBuffer stage2Buf = new ComplexBuffer(256);

    /**
     * @param deviceSampleRateHz the wideband capture rate (2.4Msps).
     * @param offsetHz           this channel's frequency minus the group's tuned center.
     * @param stage1Coeffs       shared first-decimation filter (same for every channel).
     */
    public ChannelProcessor(long deviceSampleRateHz, long offsetHz, Modulation modulation, float[] stage1Coeffs) {
        this.deviceSampleRateHz = deviceSampleRateHz;
        this.offsetHz = offsetHz;
        this.modulation = modulation;
        this.stage1 = new Decimator(stage1Coeffs, STAGE1_DECIMATION);
        this.stage2 = new Decimator(stage2CoeffsForMode(modulation), STAGE2_DECIMATION);
        this.ncoDeltaPhase = -2.0 * Math.PI * (double) offsetHz / (double) deviceSampleRateHz;
        squelch.setAuto();
    }

    public void setModulation(Modulation modulation) {
        if (this.modulation == modulation) {
            return;
        }
        this.modulation = modulation;
        this.stage2 = new Decimator(stage2CoeffsForMode(modulation), STAGE2_DECIMATION);
    }

    public void setSquelchManual(double thresholdDb) {
        squelch.setManual(thresholdDb);
    }

    public void setSquelchAuto(double marginDb) {
        squelch.setAuto(marginDb);
    }

    public void reset() {
        ncoPhase = 0.0;
        stage1.reset();
        stage2.reset();
        squelch.reset();
        prevI = 0f;
        prevQ = 0f;
        amDc = 0f;
    }

    /**
     * Processes one wideband IQ block. If wantAudio is true, demodulated audio samples (48kHz, float, roughly
     * -1..1) are appended to audioOut. Power/squelch are always evaluated.
     */
    public void process(float[] iqI, float[] iqQ, int count, boolean wantAudio, GrowableFloatArray audioOut) {
        if (count == 0) {
            return;
        }

        mixBuf.clear();
        for (int n = 0; n < count; n++) {
            float loI = (float) Math.cos(ncoPhase);
            float loQ = (float) Math.sin(ncoPhase);
            float sampleI = iqI[n];
            float sampleQ = iqQ[n];
            // Complex multiply: (sampleI + sampleQ*i) * (loI + loQ*i)
            mixBuf.append(sampleI * loI - sampleQ * loQ, sampleI * loQ + sampleQ * loI);

            ncoPhase += ncoDeltaPhase;
            if (ncoPhase > Math.PI) {
                ncoPhase -= 2.0 * Math.PI;
            } else if (ncoPhase < -Math.PI) {
                ncoPhase += 2.0 * Math.PI;
            }
        }

        stage1Buf.clear();
        stage1.process(mixBuf.iArray(), mixBuf.qArray(), 0, mixBuf.size(), stage1Buf);
        if (stage1Buf.size() == 0) {
            return;
        }

        stage2Buf.clear();
        stage2.process(stage1Buf.iArray(), stage1Buf.qArray(), 0, stage1Buf.size(), stage2Buf);
        if (stage2Buf.size() == 0) {
            return;
        }

        double sumPower = 0.0;
        int n2 = stage2Buf.size();
        for (int n = 0; n < n2; n++) {
            float si = stage2Buf.i(n);
            float sq = stage2Buf.q(n);
            sumPower += (double) si * si + (double) sq * sq;
        }
        double meanPower = sumPower / n2;
        lastPowerDb = 10.0 * Math.log10(Math.max(meanPower, 1e-12));

        squelch.update(lastPowerDb);

        if (wantAudio) {
            demodulate(stage2Buf, audioOut);
        }
    }

    private void demodulate(ComplexBuffer samples, GrowableFloatArray audioOut) {
        int count = samples.size();

        if (modulation == Modulation.AM) {
            for (int n = 0; n < count; n++) {
                float si = samples.i(n);
                float sq = samples.q(n);
                float mag = (float) Math.sqrt(si * si + sq * sq);
                amDc += AM_DC_ALPHA * (mag - amDc);
                float out = (mag - amDc) * AM_GAIN;
                out = Math.max(-1.0f, Math.min(1.0f, out));
                audioOut.append(out);
            }
            return;
        }

        // FM / NFM: polar discriminator (arctan of conjugate product with the previous sample).
        float gain = (modulation == Modulation.NFM) ? NFM_GAIN : FM_GAIN;
        for (int n = 0; n < count; n++) {
            float curI = samples.i(n);
            float curQ = samples.q(n);
            // prod = cur * conj(prev)
            float prodReal = curI * prevI + curQ * prevQ;
            float prodImag = curQ * prevI - curI * prevQ;
            float freq = (float) Math.atan2(prodImag, prodReal);
            prevI = curI;
            prevQ = curQ;
            float out = (freq / (float) Math.PI) * gain;
            out = Math.max(-1.0f, Math.min(1.0f, out));
            audioOut.append(out);
        }
    }

    public double lastPowerDb() {
        return lastPowerDb;
    }

    public boolean squelchOpen() {
        return squelch.isOpen();
    }

    public double squelchThresholdDb() {
        return squelch.thresholdDb();
    }

    public Modulation modulation() {
        return modulation;
    }

    public long offsetHz() {
        return offsetHz;
    }
}
