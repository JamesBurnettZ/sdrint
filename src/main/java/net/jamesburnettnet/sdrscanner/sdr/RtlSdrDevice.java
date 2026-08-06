package net.jamesburnettnet.sdrscanner.sdr;

import java.util.logging.Level;
import java.util.logging.Logger;

/**
 * Facade over {@link Rtl2832Device} + {@link R820Tuner} matching the shape of
 * the C++ app's {@code ISdrDevice} interface: open/close, sample rate, center
 * frequency, gain mode, streaming start/stop, and a {@link #lastError()}
 * accessor instead of throwing across the UI boundary.
 */
public final class RtlSdrDevice {
    private static final Logger LOG = Logger.getLogger(RtlSdrDevice.class.getName());
    static final long SUPPORTED_SAMPLE_RATE_HZ = 2_400_000L;

    private final UsbDeviceInfo mInfo;
    private final Rtl2832Device mDevice;
    private volatile String mLastError;

    RtlSdrDevice(UsbDeviceInfo info) {
        mInfo = info;
        mDevice = new Rtl2832Device(info.bus(), info.portAddress());
    }

    /** Opens and fully initializes the device (USB claim, baseband init, tuner detection/init). */
    boolean open() {
        try {
            mDevice.open();
            mLastError = null;
            return true;
        } catch (RuntimeException e) {
            mLastError = e.getMessage() != null ? e.getMessage() : e.toString();
            LOG.log(Level.WARNING, "Failed to open SDR device " + mInfo, e);
            try {
                mDevice.close();
            } catch (RuntimeException ignored) {
                // Best-effort cleanup of a partially-opened device.
            }
            return false;
        }
    }

    public boolean isOpen() {
        return mDevice.isOpen();
    }

    public void close() {
        try {
            mDevice.close();
        } catch (RuntimeException e) {
            LOG.log(Level.WARNING, "Error closing SDR device", e);
        }
    }

    public void setSampleRate(long hz) {
        if (hz != SUPPORTED_SAMPLE_RATE_HZ) {
            throw new IllegalArgumentException("Only " + SUPPORTED_SAMPLE_RATE_HZ + " Hz is supported, got " + hz);
        }
        mDevice.setSampleRate(Rtl2832Device.SampleRate.RATE_2_400MHZ);
    }

    public double getSampleRate() {
        return mDevice.getCurrentSampleRate();
    }

    public void setCenterFrequency(long hz) {
        mDevice.getTuner().setTunedFrequency(hz);
    }

    /** true = tuner AGC (automatic LNA/mixer/VGA gain); false = manual gain via {@link #setGain(int)}. */
    public void setGainMode(boolean automatic) {
        mDevice.getTuner().setGain(automatic ? R820Tuner.MasterGain.AUTOMATIC : R820Tuner.MasterGain.MANUAL, true);
    }

    /** Sets a manual gain step, in tenths of a dB (matches librtlsdr's rtlsdr_set_tuner_gain units). */
    public void setGain(int tenthDb) {
        mDevice.getTuner().setGain(R820Tuner.MasterGain.nearest(tenthDb), true);
    }

    public void startStreaming(IqBlockListener listener) {
        mDevice.startStreaming(listener);
    }

    public void stopStreaming() {
        mDevice.stopStreaming();
    }

    public String getName() {
        return mDevice.getDisplayName();
    }

    public String getSerial() {
        return mDevice.getUniqueId();
    }

    public String lastError() {
        return mLastError;
    }
}
