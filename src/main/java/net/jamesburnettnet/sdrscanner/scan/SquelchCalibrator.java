package net.jamesburnettnet.sdrscanner.scan;

import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.logging.Level;
import java.util.logging.Logger;

import net.jamesburnettnet.sdrscanner.dsp.ChannelProcessor;
import net.jamesburnettnet.sdrscanner.dsp.GrowableFloatArray;
import net.jamesburnettnet.sdrscanner.dsp.Modulation;
import net.jamesburnettnet.sdrscanner.sdr.RtlSdrDevice;

/**
 * One-shot helper used by the "Auto Tune" button in the add/edit frequency
 * dialog: briefly tunes the SDR to a single frequency, measures the noise
 * floor over a short capture using the same channelizer/filter chain as
 * real scanning, and reports back a suggested fixed squelch threshold.
 * Ported from the C++ app's SquelchCalibrator.
 *
 * <p>This exists as an alternative to live auto-squelch: a one-time
 * measurement produces a fixed dB value stored on the Frequency, so it
 * doesn't keep adapting while scanning.
 *
 * <p>Unlike the C++ app's blocking {@code rtlsdr_read_async}, this project's
 * {@link RtlSdrDevice#startStreaming} returns immediately (the USB event
 * pump runs on its own thread), so completion is signalled via a
 * {@link CountDownLatch} rather than the streaming call itself returning.
 */
public final class SquelchCalibrator {
    private static final Logger LOG = Logger.getLogger(SquelchCalibrator.class.getName());

    // ~16384 samples per callback at 2.4Msps => ~6.83ms per block; ~60 blocks is a ~410ms measurement window,
    // long enough to average out short blips.
    private static final int CALIBRATION_BLOCKS = 60;
    private static final double MARGIN_DB = 10.0; // same margin auto-squelch uses above the noise floor
    private static final long CALIBRATION_TIMEOUT_SECONDS = 5;

    public interface Listener {
        void onCalibrationFinished(boolean ok, double noiseFloorDb, double suggestedSquelchDb, String error);
    }

    private final RtlSdrDevice device;
    private final long freqHz;
    private final Modulation modulation;
    private final Listener listener;

    /** device must already be open; caller must ensure nothing else (i.e. no ScanEngine) is using it concurrently. */
    public SquelchCalibrator(RtlSdrDevice device, long freqHz, Modulation modulation, Listener listener) {
        this.device = device;
        this.freqHz = freqHz;
        this.modulation = modulation;
        this.listener = listener;
    }

    /** Runs the calibration on a dedicated background thread and reports back via the listener when done. */
    public void start() {
        Thread thread = new Thread(this::run, "sdr-scanner squelch calibrator");
        thread.setDaemon(true);
        thread.start();
    }

    private void run() {
        if (device == null) {
            listener.onCalibrationFinished(false, 0.0, 0.0, "No SDR device open");
            return;
        }

        try {
            device.setSampleRate(ChannelProcessor.DEVICE_SAMPLE_RATE_HZ);
            device.setCenterFrequency(freqHz);
            device.setGainMode(true);
        } catch (RuntimeException e) {
            listener.onCalibrationFinished(false, 0.0, 0.0, "Failed to configure device: " + e.getMessage());
            return;
        }

        float[] stage1Coeffs = ChannelProcessor.buildStage1Coeffs();
        ChannelProcessor processor = new ChannelProcessor(ChannelProcessor.DEVICE_SAMPLE_RATE_HZ, 0, modulation,
                stage1Coeffs);
        // Manual, effectively-never-open threshold: we only read lastPowerDb(), squelch state is irrelevant here.
        processor.setSquelchManual(0.0);

        AtomicInteger blocksReceived = new AtomicInteger();
        double[] sumDb = {0.0}; // single-threaded access from the streaming callback only
        GrowableFloatArray scratch = new GrowableFloatArray(4096);
        CountDownLatch done = new CountDownLatch(1);

        try {
            device.startStreaming((inPhase, quadrature, count) -> {
                if (blocksReceived.get() >= CALIBRATION_BLOCKS) {
                    return;
                }
                scratch.clear();
                processor.process(inPhase, quadrature, count, false, scratch);
                sumDb[0] += processor.lastPowerDb();
                if (blocksReceived.incrementAndGet() >= CALIBRATION_BLOCKS) {
                    device.stopStreaming();
                    done.countDown();
                }
            });

            if (!done.await(CALIBRATION_TIMEOUT_SECONDS, TimeUnit.SECONDS)) {
                device.stopStreaming();
                listener.onCalibrationFinished(false, 0.0, 0.0, "Timed out waiting for samples");
                return;
            }
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            device.stopStreaming();
            listener.onCalibrationFinished(false, 0.0, 0.0, "Interrupted");
            return;
        } catch (RuntimeException e) {
            LOG.log(Level.WARNING, "Squelch calibration streaming error", e);
            device.stopStreaming();
            listener.onCalibrationFinished(false, 0.0, 0.0, e.getMessage());
            return;
        }

        int received = blocksReceived.get();
        if (received == 0) {
            listener.onCalibrationFinished(false, 0.0, 0.0, "No samples captured");
            return;
        }

        double noiseFloorDb = sumDb[0] / received;
        listener.onCalibrationFinished(true, noiseFloorDb, noiseFloorDb + MARGIN_DB, null);
    }
}
