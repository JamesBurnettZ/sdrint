package net.jamesburnettnet.sdrscanner.sdr;

import java.nio.ByteBuffer;
import java.util.logging.Level;
import java.util.logging.Logger;

/**
 * Rafael Micro R820T / R820T2 / R828D embedded tuner control, ported from
 * sdrtrunk's R8xEmbeddedTuner + R820TEmbeddedTuner + R828DEmbeddedTuner
 * (io.github.dsheirer.source.tuner.rtl.r8x) and collapsed into a single
 * class parameterized by {@link Variant}, since both chips share every
 * register/PLL/gain routine and differ only in I2C address, VCO power
 * reference, and (for R828D) an extra RF-input-selector step when tuning.
 */
final class R820Tuner {
    private static final Logger LOG = Logger.getLogger(R820Tuner.class.getName());

    private static final byte[] BIT_REV_LOOKUP = {0x0, 0x8, 0x4, 0xC, 0x2, 0xA, 0x6, 0xE, 0x1, 0x9, 0x5, 0xD, 0x3,
            0xB, 0x7, 0xF};
    static final int IF_FREQUENCY = 3_570_000;
    private static final byte VERSION = (byte) 49;

    private final Rtl2832Device mDevice;
    private final Variant mVariant;
    private final boolean mIsV4Dongle;
    private final int mVcoPowerRef;

    /** Cached copy of registers 0x00-0x1F so unchanged bytes are skipped on write (halves I2C traffic). */
    private final byte[] mShadowRegister = {
            0x00, 0x00, 0x00, 0x00, 0x00, (byte) 0x83, 0x32, 0x75, (byte) 0xC0, 0x40, (byte) 0xD6, 0x6C, (byte) 0xF5,
            0x63, 0x75, 0x68, 0x6C, (byte) 0x83, (byte) 0x80, 0x00, 0x0F, 0x00, (byte) 0xC0, 0x30, 0x48, (byte) 0xCC,
            0x60, 0x00, 0x54, (byte) 0xAE, 0x4A, (byte) 0xC0};

    R820Tuner(Rtl2832Device device, Variant variant, boolean isV4Dongle) {
        mDevice = device;
        mVariant = variant;
        mIsV4Dongle = isV4Dongle;
        mVcoPowerRef = variant.vcoPowerRef;
    }

    Variant getVariant() {
        return mVariant;
    }

    // --- Lifecycle --------------------------------------------------------------

    void initTuner() {
        mDevice.writeDemodRegister(Rtl2832Device.Page.ONE, (short) 0xB1, 0x1A, 1);
        mDevice.writeDemodRegister(Rtl2832Device.Page.ZERO, (short) 0x08, 0x4D, 1);
        mDevice.setIFFrequency(IF_FREQUENCY);
        mDevice.writeDemodRegister(Rtl2832Device.Page.ONE, (short) 0x15, 0x01, 1);
        initializeRegisters(false);
        setTVStandard(false);
        systemFrequencySelect(0, false);
    }

    /**
     * Sets the center frequency: multiplexer selection followed by PLL lock, then (R828D only) the RF input
     * selector / notch-filter logic for rtl-sdr.com Blog V4 dongles.
     */
    void setTunedFrequency(long frequency) {
        mDevice.getLock().lock();
        try {
            mDevice.enableI2CRepeater(true);
            boolean controlI2C = false;
            long offsetFrequency = frequency + IF_FREQUENCY;
            setMux(offsetFrequency, controlI2C);
            setPLL(offsetFrequency, controlI2C);

            if (mVariant == Variant.R828D) {
                applyR828DInputSelector(frequency, controlI2C);
            }

            mDevice.enableI2CRepeater(false);
        } finally {
            mDevice.getLock().unlock();
        }
    }

    private void applyR828DInputSelector(long frequency, boolean controlI2C) {
        if (mIsV4Dongle) {
            boolean isNotchFilterFrequency = (frequency < 2_200_000)
                    || (85_000_000 < frequency && frequency < 112_000_000)
                    || (172_000_000 < frequency && frequency < 242_000_000);
            writeRegister(Register.DRAIN, isNotchFilterFrequency ? (byte) 0x00 : (byte) 0x08, controlI2C);

            if (frequency <= 28_800_000) {
                writeRegister(Register.INPUT_SELECTOR_AIR, (byte) 0x20, controlI2C);
                writeRegister(Register.INPUT_SELECTOR_CABLE_1, (byte) 0x00, controlI2C);
                writeRegister(Register.INPUT_SELECTOR_CABLE_2, (byte) 0x08, controlI2C);
            } else if (frequency < 250_000_000) {
                writeRegister(Register.INPUT_SELECTOR_AIR, (byte) 0x20, controlI2C);
                writeRegister(Register.INPUT_SELECTOR_CABLE_1, (byte) 0x40, controlI2C);
                writeRegister(Register.INPUT_SELECTOR_CABLE_2, (byte) 0x00, controlI2C);
            } else {
                writeRegister(Register.INPUT_SELECTOR_AIR, (byte) 0x00, controlI2C);
                writeRegister(Register.INPUT_SELECTOR_CABLE_1, (byte) 0x00, controlI2C);
                writeRegister(Register.INPUT_SELECTOR_CABLE_2, (byte) 0x00, controlI2C);
            }
        } else {
            byte airCableIn = (frequency > 345_000_000) ? (byte) 0x00 : (byte) 0x60;
            writeRegister(Register.INPUT_SELECTOR_AIR_AND_CABLE_1, airCableIn, controlI2C);
        }
    }

    // --- Gain ---------------------------------------------------------------------

    void setGain(MasterGain masterGain, boolean controlI2C) {
        setLNAGain(masterGain.lnaGain, controlI2C);
        setMixerGain(masterGain.mixerGain, controlI2C);
        setVGAGain(masterGain.vgaGain, controlI2C);
    }

    void setLNAGain(LNAGain gain, boolean controlI2C) {
        mDevice.getLock().lock();
        try {
            writeRegister(Register.LNA_GAIN, gain.setting, controlI2C);
        } finally {
            mDevice.getLock().unlock();
        }
    }

    void setMixerGain(MixerGain gain, boolean controlI2C) {
        mDevice.getLock().lock();
        try {
            writeRegister(Register.MIXER_GAIN, gain.setting, controlI2C);
        } finally {
            mDevice.getLock().unlock();
        }
    }

    void setVGAGain(VGAGain gain, boolean controlI2C) {
        mDevice.getLock().lock();
        try {
            writeRegister(Register.VGA_GAIN, gain.setting, controlI2C);
        } finally {
            mDevice.getLock().unlock();
        }
    }

    // --- Register access (shadow-cached) -------------------------------------------

    private synchronized void writeRegister(Register register, byte value, boolean controlI2C) {
        byte current = mShadowRegister[register.register];
        if (register.mask != 0) {
            value = (byte) ((current & ~register.mask) | (value & register.mask));
        }
        if (value != current) {
            mDevice.writeI2CRegister(mVariant.i2cWriteAddress, (byte) register.register, value, controlI2C);
            mShadowRegister[register.register] = value;
        }
    }

    private static int bitReverse(int value) {
        return BIT_REV_LOOKUP[value & 0x0F] << 4 | BIT_REV_LOOKUP[(value & 0xF0) >> 4];
    }

    private int getStatusRegister(int register) {
        ByteBuffer buffer = ByteBuffer.allocateDirect(5);
        mDevice.read(mVariant.i2cWriteAddress, Rtl2832Device.Block.I2C, buffer);
        return bitReverse(buffer.get(register) & 0xFF);
    }

    private void initializeRegisters(boolean controlI2C) {
        for (int x = 5; x < mShadowRegister.length; x++) {
            mDevice.writeI2CRegister(mVariant.i2cWriteAddress, (byte) x, mShadowRegister[x], controlI2C);
        }
    }

    // --- PLL / mux / calibration, verbatim from sdrtrunk's R8xEmbeddedTuner -----------

    private void setPLL(long frequency, boolean controlI2C) {
        writeRegister(Register.REFERENCE_DIVIDER_2, (byte) 0x00, controlI2C);
        writeRegister(Register.PLL_AUTOTUNE, (byte) 0x00, controlI2C);
        writeRegister(Register.VCO_CURRENT, (byte) 0x80, controlI2C);

        FrequencyDivider divider = FrequencyDivider.fromFrequency(frequency);
        int statusRegister4 = getStatusRegister(4);
        int vcoFineTune = (statusRegister4 & 0x30) >> 4;
        int divNum = divider.getDividerNumber(vcoFineTune, mVcoPowerRef);
        writeRegister(Register.DIVIDER, (byte) (divNum << 5), controlI2C);

        Integral integral = divider.getIntegral(frequency);
        writeRegister(Register.PLL, integral.registerValue, controlI2C);

        int sdm = divider.getSDM(integral, frequency);
        if (sdm != 0) {
            writeRegister(Register.SIGMA_DELTA_MODULATOR_POWER, (byte) 0x00, controlI2C);
            writeRegister(Register.SIGMA_DELTA_MODULATOR_MSB, (byte) ((sdm >> 8) & 0xFF), controlI2C);
            writeRegister(Register.SIGMA_DELTA_MODULATOR_LSB, (byte) (sdm & 0xFF), controlI2C);
        } else {
            writeRegister(Register.SIGMA_DELTA_MODULATOR_POWER, (byte) 0x08, controlI2C);
        }

        if (!isPLLLocked()) {
            LOG.info("PLL not locked on first attempt - increasing VCO current");
            writeRegister(Register.VCO_CURRENT, (byte) 0x60, controlI2C);
            if (!isPLLLocked()) {
                throw new TunerException("R820Tuner - couldn't achieve PLL lock on frequency " + frequency);
            }
        }

        writeRegister(Register.PLL_AUTOTUNE_VARIANT, (byte) 0x08, controlI2C);
    }

    private boolean isPLLLocked() {
        return (getStatusRegister(2) & 0x40) == 0x40;
    }

    private void setMux(long frequency, boolean controlI2C) {
        FrequencyRange range = FrequencyRange.forFrequency(frequency);
        writeRegister(Register.DRAIN, range.openDrain, controlI2C);
        writeRegister(Register.RF_POLY_MUX, range.rfMuxPolyMux, controlI2C);
        writeRegister(Register.TF_BAND, range.tfc, controlI2C);
        writeRegister(Register.PLL_XTAL_CAPACITOR_AND_DRIVE, range.xtalHighCap0p, controlI2C);
        writeRegister(Register.UNKNOWN_REGISTER_8, (byte) 0x00, controlI2C);
        writeRegister(Register.UNKNOWN_REGISTER_9, (byte) 0x00, controlI2C);
    }

    private void systemFrequencySelect(long frequency, boolean controlI2C) {
        writeRegister(Register.LNA_TOP2, (byte) 0xE5, controlI2C);

        byte mixerTop;
        byte cpCur;
        byte divBufCur;
        if (frequency == 506_000_000 || frequency == 666_000_000 || frequency == 818_000_000) {
            mixerTop = (byte) 0x14;
            cpCur = (byte) 0x28;
            divBufCur = (byte) 0x20;
        } else {
            mixerTop = (byte) 0x24;
            cpCur = (byte) 0x38;
            divBufCur = (byte) 0x30;
        }

        writeRegister(Register.MIXER_TOP, mixerTop, controlI2C);
        writeRegister(Register.LNA_VTH_L, (byte) 0x53, controlI2C);
        writeRegister(Register.MIXER_VTH_L, (byte) 0x75, controlI2C);
        writeRegister(Register.INPUT_SELECTOR_AIR_AND_CABLE_1, (byte) 0x00, controlI2C);
        writeRegister(Register.INPUT_SELECTOR_CABLE_2, (byte) 0x00, controlI2C);
        writeRegister(Register.CP_CUR, cpCur, controlI2C);
        writeRegister(Register.DIVIDER_BUFFER_CURRENT, divBufCur, controlI2C);
        writeRegister(Register.FILTER_CURRENT, (byte) 0x40, controlI2C);
        writeRegister(Register.LNA_TOP, (byte) 0x00, controlI2C);
        writeRegister(Register.MIXER_TOP2, (byte) 0x00, controlI2C);
        writeRegister(Register.PRE_DETECT, (byte) 0x00, controlI2C);
        writeRegister(Register.AGC_CLOCK, (byte) 0x30, controlI2C);
        writeRegister(Register.LNA_TOP, (byte) 0x18, controlI2C);
        writeRegister(Register.MIXER_TOP2, mixerTop, controlI2C);
        writeRegister(Register.LNA_DISCHARGE_CURRENT, (byte) 0x14, controlI2C);
        writeRegister(Register.AGC_CLOCK, (byte) 0x20, controlI2C);
    }

    /** Partial port of librtlsdr's r82xx_set_tv_standard(): sets standard to digital-TV to support SDR-only use. */
    private void setTVStandard(boolean controlI2C) {
        writeRegister(Register.XTAL_CHECK, (byte) 0x00, controlI2C);
        writeRegister(Register.VERSION, VERSION, controlI2C);
        writeRegister(Register.LNA_TOP, (byte) 0x00, controlI2C);

        int calibrationCode = 0;
        for (int x = 0; x < 2; x++) {
            writeRegister(Register.FILTER_CAPACITOR, (byte) 0x6B, controlI2C);
            writeRegister(Register.CALIBRATION_CLOCK, (byte) 0x04, controlI2C);
            writeRegister(Register.PLL_XTAL_CAPACITOR, (byte) 0x00, controlI2C);

            setPLL(56_000_000, controlI2C);

            writeRegister(Register.CALIBRATION_TRIGGER, (byte) 0x10, controlI2C);
            writeRegister(Register.CALIBRATION_TRIGGER, (byte) 0x00, controlI2C);
            writeRegister(Register.CALIBRATION_CLOCK, (byte) 0x00, controlI2C);

            calibrationCode = getStatusRegister(4) & 0x0F;
            if (calibrationCode == 0 || calibrationCode == 0x0F) {
                LOG.warning("R820Tuner TV-standard calibration was not successful, code=" + calibrationCode);
            }
        }

        if (calibrationCode == 0x0F) {
            calibrationCode = 0;
        }

        byte filtQ = 0x10;
        writeRegister(Register.FILTER_CALIBRATION_CODE, (byte) (calibrationCode | filtQ), controlI2C);
        writeRegister(Register.BANDWIDTH_FILTER_GAIN_HIGHPASS_FILTER_CORNER, (byte) 0x6B, controlI2C);
        writeRegister(Register.IMAGE_REVERSE, (byte) 0x00, controlI2C);
        writeRegister(Register.FILTER_GAIN, (byte) 0x10, controlI2C);
        writeRegister(Register.CHANNEL_FILTER_EXTENSION, (byte) 0x60, controlI2C);
        writeRegister(Register.LOOP_THROUGH, (byte) 0x00, controlI2C);
        writeRegister(Register.LOOP_THROUGH_ATTENUATION, (byte) 0x00, controlI2C);
        writeRegister(Register.FILTER_EXTENSION_WIDEST, (byte) 0x00, controlI2C);
        writeRegister(Register.RF_POLY_FILTER_CURRENT, (byte) 0x60, controlI2C);
    }

    // --- Value types ----------------------------------------------------------------

    enum Variant {
        R820T((byte) 0x34, (byte) 0x35, 2),
        R828D((byte) 0x74, (byte) 0x75, 1);

        final byte i2cWriteAddress;
        final byte i2cReadAddress;
        final int vcoPowerRef;

        Variant(byte writeAddress, byte readAddress, int vcoPowerRef) {
            this.i2cWriteAddress = writeAddress;
            this.i2cReadAddress = readAddress;
            this.vcoPowerRef = vcoPowerRef;
        }
    }

    enum VGAGain {
        GAIN_0(0x00), GAIN_26(0x01), GAIN_52(0x02), GAIN_82(0x03), GAIN_124(0x04), GAIN_159(0x05), GAIN_183(0x06),
        GAIN_196(0x07), GAIN_210(0x08), GAIN_242(0x09), GAIN_278(0x0A), GAIN_312(0x0B), GAIN_347(0x0C),
        GAIN_384(0x0D), GAIN_419(0x0E), GAIN_455(0x0F);

        final byte setting;

        VGAGain(int setting) {
            this.setting = (byte) setting;
        }
    }

    enum LNAGain {
        AUTOMATIC(0x00), GAIN_0(0x10), GAIN_9(0x11), GAIN_21(0x12), GAIN_61(0x13), GAIN_99(0x14), GAIN_112(0x15),
        GAIN_143(0x16), GAIN_165(0x17), GAIN_191(0x18), GAIN_222(0x19), GAIN_248(0x1A), GAIN_262(0x1B),
        GAIN_281(0x1C), GAIN_286(0x1D), GAIN_321(0x1E), GAIN_334(0x1F);

        final byte setting;

        LNAGain(int setting) {
            this.setting = (byte) setting;
        }
    }

    enum MixerGain {
        AUTOMATIC(0x10), GAIN_0(0x00), GAIN_5(0x01), GAIN_15(0x02), GAIN_25(0x03), GAIN_44(0x04), GAIN_53(0x05),
        GAIN_63(0x06), GAIN_88(0x07), GAIN_105(0x08), GAIN_115(0x09), GAIN_123(0x0A), GAIN_139(0x0B),
        GAIN_152(0x0C), GAIN_158(0x0D), GAIN_161(0x0E), GAIN_153(0x0F);

        final byte setting;

        MixerGain(int setting) {
            this.setting = (byte) setting;
        }
    }

    /** Combined LNA+Mixer+VGA gain steps. Labels are approximate tenths-of-dB, matching librtlsdr's gain units. */
    enum MasterGain {
        AUTOMATIC(-1, VGAGain.GAIN_312, LNAGain.AUTOMATIC, MixerGain.AUTOMATIC),
        MANUAL(0, VGAGain.GAIN_210, LNAGain.GAIN_248, MixerGain.GAIN_123),
        GAIN_0(0, VGAGain.GAIN_210, LNAGain.GAIN_0, MixerGain.GAIN_0),
        GAIN_9(9, VGAGain.GAIN_210, LNAGain.GAIN_9, MixerGain.GAIN_0),
        GAIN_14(14, VGAGain.GAIN_210, LNAGain.GAIN_9, MixerGain.GAIN_5),
        GAIN_26(26, VGAGain.GAIN_210, LNAGain.GAIN_21, MixerGain.GAIN_5),
        GAIN_36(36, VGAGain.GAIN_210, LNAGain.GAIN_21, MixerGain.GAIN_15),
        GAIN_76(76, VGAGain.GAIN_210, LNAGain.GAIN_61, MixerGain.GAIN_15),
        GAIN_86(86, VGAGain.GAIN_210, LNAGain.GAIN_61, MixerGain.GAIN_25),
        GAIN_124(124, VGAGain.GAIN_210, LNAGain.GAIN_99, MixerGain.GAIN_25),
        GAIN_143(143, VGAGain.GAIN_210, LNAGain.GAIN_99, MixerGain.GAIN_44),
        GAIN_156(156, VGAGain.GAIN_210, LNAGain.GAIN_112, MixerGain.GAIN_44),
        GAIN_165(165, VGAGain.GAIN_210, LNAGain.GAIN_112, MixerGain.GAIN_53),
        GAIN_196(196, VGAGain.GAIN_210, LNAGain.GAIN_143, MixerGain.GAIN_53),
        GAIN_208(208, VGAGain.GAIN_210, LNAGain.GAIN_143, MixerGain.GAIN_63),
        GAIN_228(228, VGAGain.GAIN_210, LNAGain.GAIN_165, MixerGain.GAIN_63),
        GAIN_253(253, VGAGain.GAIN_210, LNAGain.GAIN_165, MixerGain.GAIN_88),
        GAIN_279(279, VGAGain.GAIN_210, LNAGain.GAIN_191, MixerGain.GAIN_88),
        GAIN_296(296, VGAGain.GAIN_210, LNAGain.GAIN_191, MixerGain.GAIN_105),
        GAIN_327(327, VGAGain.GAIN_210, LNAGain.GAIN_222, MixerGain.GAIN_105),
        GAIN_337(337, VGAGain.GAIN_210, LNAGain.GAIN_222, MixerGain.GAIN_115),
        GAIN_363(363, VGAGain.GAIN_210, LNAGain.GAIN_248, MixerGain.GAIN_115),
        GAIN_371(371, VGAGain.GAIN_210, LNAGain.GAIN_248, MixerGain.GAIN_123),
        GAIN_385(385, VGAGain.GAIN_210, LNAGain.GAIN_262, MixerGain.GAIN_123),
        GAIN_401(401, VGAGain.GAIN_210, LNAGain.GAIN_262, MixerGain.GAIN_139),
        GAIN_420(420, VGAGain.GAIN_210, LNAGain.GAIN_281, MixerGain.GAIN_139),
        GAIN_433(433, VGAGain.GAIN_210, LNAGain.GAIN_281, MixerGain.GAIN_152),
        GAIN_438(438, VGAGain.GAIN_210, LNAGain.GAIN_286, MixerGain.GAIN_152),
        GAIN_444(444, VGAGain.GAIN_210, LNAGain.GAIN_286, MixerGain.GAIN_158),
        GAIN_479(479, VGAGain.GAIN_210, LNAGain.GAIN_321, MixerGain.GAIN_158),
        GAIN_482(482, VGAGain.GAIN_210, LNAGain.GAIN_321, MixerGain.GAIN_161),
        GAIN_495(495, VGAGain.GAIN_210, LNAGain.GAIN_334, MixerGain.GAIN_161);

        final int tenthDb;
        final VGAGain vgaGain;
        final LNAGain lnaGain;
        final MixerGain mixerGain;

        MasterGain(int tenthDb, VGAGain vga, LNAGain lna, MixerGain mixer) {
            this.tenthDb = tenthDb;
            this.vgaGain = vga;
            this.lnaGain = lna;
            this.mixerGain = mixer;
        }

        /** Nearest fixed (non-AUTOMATIC/MANUAL) gain step to the requested tenths-of-a-dB value. */
        static MasterGain nearest(int tenthDb) {
            MasterGain best = GAIN_0;
            int bestDelta = Integer.MAX_VALUE;
            for (MasterGain gain : values()) {
                if (gain == AUTOMATIC || gain == MANUAL) {
                    continue;
                }
                int delta = Math.abs(gain.tenthDb - tenthDb);
                if (delta < bestDelta) {
                    bestDelta = delta;
                    best = gain;
                }
            }
            return best;
        }
    }

    enum Register {
        LNA_GAIN(0x05, 0x1F), INPUT_SELECTOR_AIR(0x05, 0x20), INPUT_SELECTOR_CABLE_1(0x05, 0x40),
        INPUT_SELECTOR_AIR_AND_CABLE_1(0x05, 0x60), LOOP_THROUGH(0x05, 0x80), INPUT_SELECTOR_CABLE_2(0x06, 0x08),
        FILTER_GAIN(0x06, 0x30), PRE_DETECT(0x06, 0x40), MIXER_GAIN(0x07, 0x1F), IMAGE_REVERSE(0x07, 0x80),
        UNKNOWN_REGISTER_8(0x08, 0x3F), UNKNOWN_REGISTER_9(0x09, 0x3F), FILTER_CALIBRATION_CODE(0x0A, 0x1F),
        FILTER_CURRENT(0x0A, 0x60), CALIBRATION_TRIGGER(0x0B, 0x10), FILTER_CAPACITOR(0x0B, 0x60),
        BANDWIDTH_FILTER_GAIN_HIGHPASS_FILTER_CORNER(0x0B, 0xEF), XTAL_CHECK(0x0C, 0x0F), VGA_GAIN(0x0C, 0x9F),
        LNA_VTH_L(0x0D, 0x0), MIXER_VTH_L(0x0E, 0x0), CALIBRATION_CLOCK(0x0F, 0x04),
        FILTER_EXTENSION_WIDEST(0x0F, 0x80), PLL_XTAL_CAPACITOR(0x10, 0x03), PLL_XTAL_CAPACITOR_AND_DRIVE(0x10, 0x0B),
        REFERENCE_DIVIDER_2(0x10, 0x10), DIVIDER(0x10, 0xE0), CP_CUR(0x11, 0x38),
        SIGMA_DELTA_MODULATOR_POWER(0x12, 0x08), VCO_CURRENT(0x12, 0xE0), VERSION(0x13, 0x3F), PLL(0x14, 0x0),
        SIGMA_DELTA_MODULATOR_LSB(0x15, 0x0), SIGMA_DELTA_MODULATOR_MSB(0x16, 0x0), DRAIN(0x17, 0x08),
        DIVIDER_BUFFER_CURRENT(0x17, 0x30), RF_POLY_FILTER_CURRENT(0x19, 0x60), PLL_AUTOTUNE(0x1A, 0x0C),
        PLL_AUTOTUNE_VARIANT(0x1A, 0x08), AGC_CLOCK(0x1A, 0x30), RF_POLY_MUX(0x1A, 0xC3), TF_BAND(0x1B, 0x0),
        MIXER_TOP(0x1C, 0xF8), MIXER_TOP2(0x1C, 0x04), LNA_TOP(0x1D, 0x38), LNA_TOP2(0x1D, 0xC7),
        CHANNEL_FILTER_EXTENSION(0x1E, 0x60), LNA_DISCHARGE_CURRENT(0x1E, 0x1F), LOOP_THROUGH_ATTENUATION(0x1F, 0x80);

        final int register;
        final int mask;

        Register(int register, int mask) {
            this.register = register;
            this.mask = mask;
        }
    }

    enum FrequencyRange {
        RANGE_024(24_000_000L, 49_999_999L, 0x08, 0x02, 0xDF, 0x00),
        RANGE_050(50_000_000L, 54_999_999L, 0x08, 0x02, 0xBE, 0x00),
        RANGE_055(55_000_000L, 59_999_999L, 0x08, 0x02, 0x8B, 0x00),
        RANGE_060(60_000_000L, 64_999_999L, 0x08, 0x02, 0x7B, 0x00),
        RANGE_065(65_000_000L, 69_999_999L, 0x08, 0x02, 0x69, 0x00),
        RANGE_070(70_000_000L, 74_999_999L, 0x08, 0x02, 0x58, 0x00),
        RANGE_075(75_000_000L, 79_999_999L, 0x00, 0x02, 0x44, 0x00),
        RANGE_080(80_000_000L, 89_999_999L, 0x00, 0x02, 0x44, 0x00),
        RANGE_090(90_000_000L, 99_999_999L, 0x00, 0x02, 0x34, 0x00),
        RANGE_100(100_000_000L, 109_999_999L, 0x00, 0x02, 0x34, 0x00),
        RANGE_110(110_000_000L, 119_999_999L, 0x00, 0x02, 0x24, 0x00),
        RANGE_120(120_000_000L, 139_999_999L, 0x00, 0x02, 0x24, 0x00),
        RANGE_140(140_000_000L, 179_999_999L, 0x00, 0x02, 0x14, 0x00),
        RANGE_180(180_000_000L, 219_999_999L, 0x00, 0x02, 0x13, 0x00),
        RANGE_220(220_000_000L, 249_999_999L, 0x00, 0x02, 0x13, 0x00),
        RANGE_250(250_000_000L, 279_999_999L, 0x00, 0x02, 0x11, 0x00),
        RANGE_280(280_000_000L, 309_999_999L, 0x00, 0x02, 0x00, 0x00),
        RANGE_310(310_000_000L, 449_999_999L, 0x00, 0x41, 0x00, 0x00),
        RANGE_450(450_000_000L, 587_999_999L, 0x00, 0x41, 0x00, 0x00),
        RANGE_588(588_000_000L, 649_999_999L, 0x00, 0x40, 0x00, 0x00),
        RANGE_650(650_000_000L, 1_766_000_000L, 0x00, 0x40, 0x00, 0x00),
        RANGE_UNKNOWN(0L, 0L, 0x00, 0x00, 0x00, 0x00);

        final long minFrequency;
        final long maxFrequency;
        final byte openDrain;
        final byte rfMuxPolyMux;
        final byte tfc;
        final byte xtalHighCap0p;

        FrequencyRange(long min, long max, int openDrain, int rfMuxPolyMux, int tfc, int xtalHighCap0p) {
            this.minFrequency = min;
            this.maxFrequency = max;
            this.openDrain = (byte) openDrain;
            this.rfMuxPolyMux = (byte) rfMuxPolyMux;
            this.tfc = (byte) tfc;
            this.xtalHighCap0p = (byte) xtalHighCap0p;
        }

        static FrequencyRange forFrequency(long frequency) {
            for (FrequencyRange range : values()) {
                if (range.minFrequency <= frequency && frequency <= range.maxFrequency) {
                    return range;
                }
            }
            return RANGE_UNKNOWN;
        }
    }

    /**
     * PLL frequency divider ranges (actual tuned frequency after subtracting the 3.57MHz IF): divider 0 covers
     * 860.43-1782.03MHz down to divider 7 covering 3.18-10.38MHz.
     */
    enum FrequencyDivider {
        DIVIDER_0(0, 864_000_000L, 1_785_600_000L, 28_800_000),
        DIVIDER_1(1, 432_000_000L, 892_800_000L, 14_400_000),
        DIVIDER_2(2, 216_000_000L, 460_800_000L, 7_200_000),
        DIVIDER_3(3, 108_000_000L, 223_200_000L, 3_600_000),
        DIVIDER_4(4, 54_000_000L, 111_600_000L, 1_800_000),
        DIVIDER_5(5, 27_000_000L, 55_800_000L, 900_000),
        DIVIDER_6(6, 13_500_000L, 27_900_000L, 450_000),
        DIVIDER_7(7, 6_750_000L, 13_950_000L, 225_000);

        final int dividerNumber;
        final long minFrequency;
        final long maxFrequency;
        final int integralUnitValue;

        FrequencyDivider(int dividerNumber, long minFrequency, long maxFrequency, int integralUnitValue) {
            this.dividerNumber = dividerNumber;
            this.minFrequency = minFrequency;
            this.maxFrequency = maxFrequency;
            this.integralUnitValue = integralUnitValue;
        }

        boolean contains(long frequency) {
            return minFrequency <= frequency && frequency <= maxFrequency;
        }

        static FrequencyDivider fromFrequency(long frequency) {
            for (FrequencyDivider divider : values()) {
                if (divider.contains(frequency)) {
                    return divider;
                }
            }
            return DIVIDER_5;
        }

        int getDividerNumber(int vcoFineTune, int vcoPowerRef) {
            if (vcoFineTune < vcoPowerRef) {
                return dividerNumber - 1;
            } else if (vcoFineTune > vcoPowerRef) {
                return dividerNumber + 1;
            }
            return dividerNumber;
        }

        Integral getIntegral(long frequency) {
            if (!contains(frequency)) {
                throw new IllegalArgumentException("PLL frequency " + frequency + " not valid for divider " + this);
            }
            int delta = (int) (frequency - minFrequency);
            int integral = (int) ((double) delta / (double) integralUnitValue);
            return Integral.fromValue(integral);
        }

        int getSDM(Integral integral, long frequency) {
            if (!contains(frequency)) {
                return 0;
            }
            int delta = (int) (frequency - minFrequency - ((long) integral.number * integralUnitValue));
            double fractional = (double) delta / (double) integralUnitValue;
            return (int) (fractional * 0x10000) & 0xFFFF;
        }
    }

    /** PLL integral values; each represents one unit of the divided crystal frequency. */
    enum Integral {
        I00(0, 0x44), I01(1, 0x84), I02(2, 0xC4), I03(3, 0x05), I04(4, 0x45), I05(5, 0x85), I06(6, 0xC5), I07(7, 0x06),
        I08(8, 0x46), I09(9, 0x86), I10(10, 0xC6), I11(11, 0x07), I12(12, 0x47), I13(13, 0x87), I14(14, 0xC7),
        I15(15, 0x08), I16(16, 0x48), I17(17, 0x88), I18(18, 0xC8), I19(19, 0x09), I20(20, 0x49), I21(21, 0x89),
        I22(22, 0xC9), I23(23, 0x0A), I24(24, 0x4A), I25(25, 0x8A), I26(26, 0xCA), I27(27, 0x0B), I28(28, 0x4B),
        I29(29, 0x8B), I30(30, 0xCB), I31(31, 0x0C);

        final int number;
        final byte registerValue;

        Integral(int number, int registerValue) {
            this.number = number;
            this.registerValue = (byte) registerValue;
        }

        static Integral fromValue(int value) {
            if (value < 0 || value > 31) {
                throw new IllegalArgumentException("PLL integral value " + value + " must be 0-31");
            }
            return values()[value];
        }
    }
}
