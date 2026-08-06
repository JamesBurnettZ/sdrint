package net.jamesburnettnet.sdrscanner.audio;

import java.util.logging.Level;
import java.util.logging.Logger;

import javax.sound.sampled.AudioFormat;
import javax.sound.sampled.AudioSystem;
import javax.sound.sampled.FloatControl;
import javax.sound.sampled.LineUnavailableException;
import javax.sound.sampled.SourceDataLine;

import net.jamesburnettnet.sdrscanner.dsp.GrowableFloatArray;

/**
 * Owns the {@link SourceDataLine} and exposes a simple start/stop/push/mute
 * API, ported from the C++ app's AudioOutput/AudioRingBuffer. 48kHz mono
 * Int16, matching ChannelProcessor's output rate exactly (no resampling).
 *
 * <p>Threading model differs from the C++ original: Qt's QAudioSink <em>pulls</em>
 * from a QIODevice on its own backend thread, calling readData() whenever it
 * wants more data. javax.sound.sampled's SourceDataLine is instead fed by
 * <em>pushing</em> bytes via a blocking write() call, which is what
 * naturally paces this class's dedicated pump thread to real playback rate
 * (analogous to sdrtrunk's fixed-interval blocking-write AudioOutput). The
 * bounded ring buffer + silence-padding-instead-of-stalling design is kept
 * exactly as in the C++ app.
 */
public final class AudioOutput {
    private static final Logger LOG = Logger.getLogger(AudioOutput.class.getName());

    private static final int SAMPLE_RATE_HZ = 48000;
    private static final int MAX_BUFFERED_BYTES = 48000 * 2; // ~1s cap (Int16 mono), bounds worst-case latency
    private static final int CHUNK_SAMPLES = 960; // 20ms @ 48kHz
    private static final int CHUNK_BYTES = CHUNK_SAMPLES * 2;

    private final ByteRingBuffer ringBuffer = new ByteRingBuffer(MAX_BUFFERED_BYTES);
    private final byte[] conversionScratch = new byte[1 << 16]; // reused by pushAudio to avoid per-call allocation

    private volatile boolean muted;
    private volatile double volume = 0.8;

    private SourceDataLine line;
    private Thread pumpThread;
    private volatile boolean running;

    public synchronized void start() {
        if (line != null) {
            return;
        }
        try {
            openLine();
        } catch (LineUnavailableException e) {
            LOG.log(Level.WARNING, "Couldn't open audio output line", e);
            return;
        }

        running = true;
        pumpThread = new Thread(this::pumpLoop, "sdr-scanner audio pump");
        pumpThread.setDaemon(true);
        pumpThread.start();
    }

    public void stop() {
        // Deliberately releases the monitor before joining the pump thread: reopen() (called from the pump
        // thread itself, e.g. mid-write-failure) also needs this monitor, so joining while holding it would
        // deadlock if a reopen happened to be in flight at shutdown.
        Thread threadToJoin;
        synchronized (this) {
            running = false;
            threadToJoin = pumpThread;
            pumpThread = null;
        }

        if (threadToJoin != null) {
            threadToJoin.interrupt();
            try {
                threadToJoin.join(500);
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
            }
        }

        synchronized (this) {
            closeLine();
            ringBuffer.clear();
        }
    }

    public void setMuted(boolean muted) {
        this.muted = muted;
    }

    public boolean isMuted() {
        return muted;
    }

    public void setVolume(double linear01) {
        volume = Math.max(0.0, Math.min(1.0, linear01));
        applyVolume();
    }

    /** Thread-safe: called from the scan engine's worker thread. */
    public void pushAudio(GrowableFloatArray samples) {
        int count = samples.size();
        if (muted || count == 0) {
            return;
        }

        byte[] out = count * 2 <= conversionScratch.length ? conversionScratch : new byte[count * 2];
        for (int n = 0; n < count; n++) {
            float v = Math.max(-1.0f, Math.min(1.0f, samples.get(n)));
            short pcm = (short) (v * 32760.0f);
            out[n * 2] = (byte) (pcm & 0xFF);
            out[n * 2 + 1] = (byte) ((pcm >> 8) & 0xFF);
        }
        ringBuffer.write(out, count * 2);
    }

    private void openLine() throws LineUnavailableException {
        AudioFormat format = new AudioFormat(AudioFormat.Encoding.PCM_SIGNED, SAMPLE_RATE_HZ, 16, 1, 2,
                SAMPLE_RATE_HZ, false);
        line = AudioSystem.getSourceDataLine(format);
        line.open(format);
        applyVolume();
        line.start();
    }

    private void closeLine() {
        if (line != null) {
            try {
                line.stop();
                line.close();
            } catch (RuntimeException e) {
                LOG.log(Level.WARNING, "Error closing audio output line", e);
            }
            line = null;
        }
    }

    /** Recovers from a dead sink (e.g. the OS default output device changed or was disabled). */
    private synchronized void reopen() {
        if (!running) {
            return;
        }
        closeLine();
        try {
            openLine();
        } catch (LineUnavailableException e) {
            LOG.log(Level.WARNING, "Couldn't reopen audio output line", e);
        }
    }

    private void applyVolume() {
        if (line == null) {
            return;
        }
        if (line.isControlSupported(FloatControl.Type.MASTER_GAIN)) {
            FloatControl gain = (FloatControl) line.getControl(FloatControl.Type.MASTER_GAIN);
            float db = volume <= 0.0 ? gain.getMinimum() : (float) (20.0 * Math.log10(volume));
            gain.setValue(Math.max(gain.getMinimum(), Math.min(gain.getMaximum(), db)));
        }
        // If MASTER_GAIN isn't supported, volume is left at line output level; a software-scaling fallback
        // isn't needed in practice since every mixer this app targets (desktop OS default output) exposes it.
    }

    private void pumpLoop() {
        byte[] chunk = new byte[CHUNK_BYTES];
        while (running) {
            ringBuffer.readOrSilence(chunk);
            try {
                int written = line.write(chunk, 0, CHUNK_BYTES);
                if (written <= 0) {
                    // Observed on some JDK/mixer combinations: the line silently stops accepting data. Reopening
                    // clears the error state (mirrors sdrtrunk's AudioOutput self-healing write-failure recovery).
                    LOG.warning("Audio line write() returned " + written + " -- reopening output device");
                    reopen();
                }
            } catch (RuntimeException e) {
                LOG.log(Level.WARNING, "Audio line write error -- reopening output device", e);
                reopen();
            }
        }
    }
}
