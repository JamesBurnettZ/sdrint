package net.jamesburnettnet.sdrscanner.app;

import java.util.List;
import java.util.concurrent.atomic.AtomicLong;
import java.util.concurrent.atomic.AtomicReference;

import net.jamesburnettnet.sdrscanner.sdr.RtlSdrDevice;
import net.jamesburnettnet.sdrscanner.sdr.SdrDeviceManager;
import net.jamesburnettnet.sdrscanner.sdr.UsbDeviceInfo;

/**
 * Phase 2 throwaway CLI smoke test: opens the first detected RTL2832 device,
 * tunes it, streams IQ for a few seconds, and prints power (dBFS) twice a
 * second -- a hand-run hardware validation step, not part of the shipped
 * app. Run with: ./gradlew run -PmainClass=net.jamesburnettnet.sdrscanner.app.DeviceSmokeTest
 * (or just point java at the compiled classes directly).
 *
 * Usage: DeviceSmokeTest [frequencyHz]  (defaults to 100.0 MHz)
 */
public final class DeviceSmokeTest {
    public static void main(String[] args) throws InterruptedException {
        long frequencyHz = args.length > 0 ? Long.parseLong(args[0]) : 100_000_000L;

        SdrDeviceManager manager = new SdrDeviceManager();
        List<UsbDeviceInfo> devices = manager.rescan();
        System.out.println("Found " + devices.size() + " device(s):");
        for (int i = 0; i < devices.size(); i++) {
            System.out.println("  [" + i + "] " + devices.get(i).label());
        }

        if (devices.isEmpty()) {
            System.err.println("No RTL2832 devices found.");
            System.exit(1);
        }

        RtlSdrDevice device = manager.openDevice(0);
        System.out.println("Opened: " + device.getName() + " [" + device.getSerial() + "]");

        device.setSampleRate(2_400_000L);
        device.setGainMode(true);
        device.setCenterFrequency(frequencyHz);
        System.out.printf("Tuned to %.4f MHz, streaming...%n", frequencyHz / 1_000_000.0);

        AtomicLong sumPower = new AtomicLong();
        AtomicLong sampleBlocks = new AtomicLong();
        AtomicReference<Double> lastPowerDb = new AtomicReference<>(Double.NEGATIVE_INFINITY);

        device.startStreaming((inPhase, quadrature, length) -> {
            double sumSquares = 0.0;
            for (int i = 0; i < length; i++) {
                sumSquares += inPhase[i] * (double) inPhase[i] + quadrature[i] * (double) quadrature[i];
            }
            double meanPower = sumSquares / Math.max(length, 1);
            double db = 10.0 * Math.log10(Math.max(meanPower, 1e-12));
            lastPowerDb.set(db);
            sampleBlocks.incrementAndGet();
        });

        long deadline = System.currentTimeMillis() + 8000;
        while (System.currentTimeMillis() < deadline) {
            Thread.sleep(500);
            System.out.printf("power=%.1f dBFS  blocks=%d%n", lastPowerDb.get(), sampleBlocks.get());
        }

        device.stopStreaming();
        device.close();
        System.out.println("Done.");
    }
}
