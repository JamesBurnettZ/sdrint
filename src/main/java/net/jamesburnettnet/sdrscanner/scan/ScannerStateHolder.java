package net.jamesburnettnet.sdrscanner.scan;

import java.util.concurrent.atomic.AtomicLong;
import java.util.concurrent.atomic.AtomicReference;

/**
 * Thread-safe holder: writer (the USB streaming callback) calls publish()
 * often; reader (UI timer) calls read() at its own pace. Ported from the
 * C++ app's ScannerStateHolder, using a lock-free AtomicReference instead
 * of a mutex-guarded copy.
 */
public final class ScannerStateHolder {
    private final AtomicReference<ScannerSnapshot> current = new AtomicReference<>(ScannerSnapshot.idle(false));
    private final AtomicLong counter = new AtomicLong();

    public void publish(ScannerSnapshot snapshot) {
        long updateCounter = counter.incrementAndGet();
        current.set(new ScannerSnapshot(snapshot.mode(), snapshot.deviceConnected(), snapshot.deviceName(),
                snapshot.currentFreqHz(), snapshot.currentLabel(), snapshot.currentModulation(),
                snapshot.activeFrequencyId(), snapshot.signalDb(), snapshot.squelchThresholdDb(),
                snapshot.squelchOpen(), snapshot.groupIndex(), snapshot.groupCount(), snapshot.channelIndex(),
                snapshot.channelCount(), updateCounter));
    }

    public ScannerSnapshot read() {
        return current.get();
    }
}
