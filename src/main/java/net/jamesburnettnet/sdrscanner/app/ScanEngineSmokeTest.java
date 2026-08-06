package net.jamesburnettnet.sdrscanner.app;

import java.util.List;

import net.jamesburnettnet.sdrscanner.audio.AudioOutput;
import net.jamesburnettnet.sdrscanner.dsp.Modulation;
import net.jamesburnettnet.sdrscanner.model.Frequency;
import net.jamesburnettnet.sdrscanner.scan.EngineMode;
import net.jamesburnettnet.sdrscanner.scan.ScanEngine;
import net.jamesburnettnet.sdrscanner.scan.ScannerSnapshot;
import net.jamesburnettnet.sdrscanner.scan.ScannerStateHolder;
import net.jamesburnettnet.sdrscanner.sdr.RtlSdrDevice;
import net.jamesburnettnet.sdrscanner.sdr.SdrDeviceManager;
import net.jamesburnettnet.sdrscanner.sdr.UsbDeviceInfo;

/**
 * Phase 5 throwaway CLI smoke test: runs the full ScanEngine headlessly
 * against the real dongle over a small frequency list, printing state
 * transitions and activity-log entries -- a hand-run hardware validation
 * step, not part of the shipped app.
 */
public final class ScanEngineSmokeTest {
    public static void main(String[] args) throws InterruptedException {
        SdrDeviceManager manager = new SdrDeviceManager();
        List<UsbDeviceInfo> devices = manager.rescan();
        if (devices.isEmpty()) {
            System.err.println("No RTL2832 devices found.");
            System.exit(1);
        }

        RtlSdrDevice device = manager.openDevice(0);
        System.out.println("Opened: " + device.getName() + " [" + device.getSerial() + "]");

        AudioOutput audio = new AudioOutput();
        audio.start();
        audio.setVolume(0.5);

        ScannerStateHolder stateHolder = new ScannerStateHolder();

        Frequency fm100 = new Frequency();
        fm100.setHz(100_000_000L);
        fm100.setLabel("Local FM 100.0");
        fm100.setModulation(Modulation.FM);
        fm100.setAutoSquelch(true);

        Frequency fm1079 = new Frequency();
        fm1079.setHz(107_900_000L);
        fm1079.setLabel("Local FM 107.9");
        fm1079.setModulation(Modulation.FM);
        fm1079.setAutoSquelch(true);

        Frequency quiet = new Frequency();
        quiet.setHz(433_000_000L);
        quiet.setLabel("Quiet ISM");
        quiet.setModulation(Modulation.NFM);
        quiet.setAutoSquelch(true);

        ScanEngine engine = new ScanEngine();
        engine.setErrorListener(message -> System.out.println("[ERROR] " + message));
        engine.setActivityListener((startTime, freqHz, label, modulation, durationMs) ->
                System.out.printf("[ACTIVITY] %s %.4f MHz \"%s\" %s duration=%dms%n", startTime, freqHz / 1_000_000.0,
                        label, modulation, durationMs));

        engine.configure(device, audio, stateHolder, List.of(fm100, fm1079, quiet), false);
        engine.start();

        EngineMode lastMode = null;
        long lastFreq = -1;
        long deadline = System.currentTimeMillis() + 20_000;
        while (System.currentTimeMillis() < deadline) {
            Thread.sleep(200);
            ScannerSnapshot snap = stateHolder.read();
            if (snap.mode() != lastMode || snap.currentFreqHz() != lastFreq) {
                System.out.printf("[STATE] mode=%s group=%d/%d ch=%d/%d freq=%.4fMHz label=\"%s\" signal=%.1fdBFS " +
                                "threshold=%.1fdBFS squelchOpen=%b%n",
                        snap.mode(), snap.groupIndex() + 1, snap.groupCount(), snap.channelIndex() + 1,
                        snap.channelCount(), snap.currentFreqHz() / 1_000_000.0, snap.currentLabel(), snap.signalDb(),
                        snap.squelchThresholdDb(), snap.squelchOpen());
                lastMode = snap.mode();
                lastFreq = snap.currentFreqHz();
            }
        }

        System.out.println("Stopping...");
        engine.stop();
        audio.stop();
        device.close();
        System.out.println("Done.");
    }
}
