package net.jamesburnettnet.sdrscanner.scan;

import java.time.Instant;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.logging.Level;
import java.util.logging.Logger;

import net.jamesburnettnet.sdrscanner.audio.AudioOutput;
import net.jamesburnettnet.sdrscanner.dsp.ChannelProcessor;
import net.jamesburnettnet.sdrscanner.dsp.GrowableFloatArray;
import net.jamesburnettnet.sdrscanner.dsp.HumFilter;
import net.jamesburnettnet.sdrscanner.model.Frequency;
import net.jamesburnettnet.sdrscanner.sdr.RtlSdrDevice;

/**
 * Tunes the RTL-SDR to one capture group at a time, streams IQ, and on
 * every incoming block evaluates squelch on <em>all</em> channels in the
 * current group at once (the speed win from grouping) before deciding to
 * dwell, lock onto a channel, or advance to the next group. Ported from
 * the C++ app's ScanEngine. Reused for both regular scanning and Explore
 * mode: Explore just supplies a synthetic frequency list generated from a
 * start/end/step sweep.
 *
 * <p><b>Threading model differs from the C++ original</b>, and this is
 * load-bearing, not cosmetic: the C++ app's {@code rtlsdr_read_async} is a
 * <em>blocking</em> call that runs the streaming callback on the calling
 * (scan) thread for the whole session, and librtlsdr documents that its
 * cancel function may only be called from within that same callback
 * thread -- hence routing both stop and retune through careful
 * cross-thread signalling. This project's {@link RtlSdrDevice#startStreaming}
 * is non-blocking: the per-block callback instead fires from the device's
 * own internal USB event-pump thread. That thread must never be blocked
 * re-entering itself, so:
 * <ul>
 *   <li>{@link #stop()} is expected to be called from a different thread (typically the UI thread) --
 *       it calls {@code device.stopStreaming()} directly and synchronously, which internally joins the USB
 *       pump thread; calling it <em>from</em> that pump thread (i.e. from inside {@link #onSamples}) would
 *       be a self-join and hang.</li>
 *   <li>Retunes triggered by a group switch (decided inside {@link #onSamples}, i.e. on the pump thread) are
 *       dispatched to a small dedicated executor rather than calling {@code setCenterFrequency} inline, to
 *       avoid issuing a synchronous USB control transfer reentrantly from within the same thread that's
 *       actively dispatching USB transfer-completion callbacks.</li>
 * </ul>
 */
public final class ScanEngine {
    private static final Logger LOG = Logger.getLogger(ScanEngine.class.getName());

    // ~16384 samples per callback at 2.4Msps => ~6.83ms per block.
    //
    // DWELL_BLOCKS_IDLE controls how often we retune to the next capture group while idle-scanning. Every
    // retune is a burst of I2C register writes to the tuner over the same USB link that's also streaming
    // samples continuously; retuning too aggressively starves those control transfers. Since grouping already
    // lets us check every channel in a group at once, there's no need to hop groups fast -- this keeps retunes
    // infrequent enough to leave the USB control endpoint room to breathe.
    private static final int DWELL_BLOCKS_IDLE = 22; // ~150ms per group while nothing is active
    private static final int HANG_BLOCKS = 150; // ~1.0s hang time after a signal drops
    private static final int DISPLAY_STEP_BLOCKS = 2; // ~14ms per LCD cursor step while idle-scanning

    // Activity log entries shorter than this are almost always a brief squelch blip rather than a real
    // transmission; skip logging them so the log stays meaningful instead of filling with noise.
    private static final long MIN_LOGGED_DURATION_MS = 150;

    public interface ErrorListener {
        void onError(String message);
    }

    /**
     * Emitted once a transmission ends (i.e. that channel's squelch goes from open back to closed), covering
     * every channel in whichever group is currently tuned -- not just the one being displayed/held. That's
     * what lets the activity log show traffic on a channel other than the one you're currently parked on.
     */
    public interface ActivityListener {
        void onActivity(Instant startTime, long freqHz, String label, net.jamesburnettnet.sdrscanner.dsp.Modulation modulation,
                         long durationMs);
    }

    private RtlSdrDevice device;
    private AudioOutput audioOutput;
    private ScannerStateHolder stateHolder;
    private List<Frequency> frequencies = List.of();
    private boolean isExplore;
    private ErrorListener errorListener;
    private ActivityListener activityListener;

    private List<ScanGroup> groups = List.of();
    private float[] stage1Coeffs;
    private List<List<ChannelProcessor>> allProcessors = List.of();
    private List<boolean[]> allWasOpen = List.of();
    private List<long[]> allOpenStartMs = List.of();

    private int groupIndex;
    private int blocksInGroup;
    private volatile boolean locked;
    private int lockedChannelIdx = -1;
    private int hangBlocks;

    // Purely cosmetic: while idle-scanning a group, all channels in it are actually squelch-checked every
    // block (that's the speed win), but we rotate which one the UI shows so it still reads as a scanner
    // "looping through" frequencies rather than sitting still.
    private int displayCursor;
    private int blocksSinceDisplayStep;

    private volatile boolean stopRequested;

    // humFilterEnabled/Hz are set from the UI thread; humFilter itself and humFilterConfiguredHz are only ever
    // touched from onSamples (the USB pump thread), which lazily rebuilds the filter when it notices the
    // desired Hz changed.
    private volatile boolean humFilterEnabled = true;
    private volatile int humFilterHz = 60;
    private final HumFilter humFilter = new HumFilter();
    private int humFilterConfiguredHz;

    private final GrowableFloatArray audioScratch = new GrowableFloatArray(4096);
    private ExecutorService retuneExecutor;

    /** Must be called before {@link #start()}; device must already be open. */
    public void configure(RtlSdrDevice device, AudioOutput audioOutput, ScannerStateHolder stateHolder,
                           List<Frequency> frequencies, boolean isExplore) {
        this.device = device;
        this.audioOutput = audioOutput;
        this.stateHolder = stateHolder;
        this.frequencies = frequencies;
        this.isExplore = isExplore;
    }

    public void setErrorListener(ErrorListener listener) {
        this.errorListener = listener;
    }

    public void setActivityListener(ActivityListener listener) {
        this.activityListener = listener;
    }

    /** Thread-safe, effective live (no restart needed): mains-hum notch filter applied to demodulated audio. */
    public void setHumFilterEnabled(boolean enabled) {
        humFilterEnabled = enabled;
    }

    public void setHumFilterHz(int hz) {
        humFilterHz = hz;
    }

    public boolean isLocked() {
        return locked;
    }

    public void start() {
        if (device == null || !device.isOpen()) {
            reportError("No SDR device open");
            return;
        }

        stopRequested = false;

        try {
            device.setSampleRate(ChannelProcessor.DEVICE_SAMPLE_RATE_HZ);
            device.setGainMode(true); // AGC by default -- keeps v1 simple
        } catch (RuntimeException e) {
            reportError("Failed to configure device: " + e.getMessage());
            return;
        }

        groups = ScanGroup.buildGroups(frequencies);
        if (groups.isEmpty()) {
            reportError("No enabled frequencies to scan");
            return;
        }

        stage1Coeffs = ChannelProcessor.buildStage1Coeffs();
        buildAllProcessors();

        groupIndex = 0;
        blocksInGroup = 0;
        locked = false;
        lockedChannelIdx = -1;
        hangBlocks = 0;
        displayCursor = 0;
        blocksSinceDisplayStep = 0;
        humFilterConfiguredHz = 0;

        retuneExecutor = Executors.newSingleThreadExecutor(r -> {
            Thread t = new Thread(r, "sdr-scanner retune");
            t.setDaemon(true);
            return t;
        });

        try {
            device.setCenterFrequency(groups.get(0).centerHz);
        } catch (RuntimeException e) {
            reportError("Failed to tune device: " + e.getMessage());
            shutdownRetuneExecutor();
            return;
        }

        publishSnapshot();
        device.startStreaming(this::onSamples);
    }

    /** Stops the scan session. Must be called from a thread other than the device's USB event-pump thread. */
    public void stop() {
        stopRequested = true;
        if (device != null) {
            device.stopStreaming();
        }
        shutdownRetuneExecutor();

        if (stateHolder != null) {
            ScannerSnapshot finalSnapshot = ScannerSnapshot.idle(device != null && device.isOpen());
            stateHolder.publish(finalSnapshot);
        }
    }

    private void shutdownRetuneExecutor() {
        ExecutorService executor = retuneExecutor;
        retuneExecutor = null;
        if (executor != null) {
            executor.shutdownNow();
        }
    }

    private void reportError(String message) {
        if (errorListener != null) {
            errorListener.onError(message);
        }
    }

    private void buildAllProcessors() {
        List<List<ChannelProcessor>> processors = new ArrayList<>(groups.size());
        List<boolean[]> wasOpen = new ArrayList<>(groups.size());
        List<long[]> openStartMs = new ArrayList<>(groups.size());

        for (ScanGroup group : groups) {
            List<ChannelProcessor> groupProcs = new ArrayList<>(group.channels.size());
            for (GroupChannel ch : group.channels) {
                ChannelProcessor proc = new ChannelProcessor(ChannelProcessor.DEVICE_SAMPLE_RATE_HZ, ch.offsetHz,
                        ch.frequency.getModulation(), stage1Coeffs);
                if (ch.frequency.isAutoSquelch()) {
                    proc.setSquelchAuto(10.0);
                } else {
                    proc.setSquelchManual(ch.frequency.getSquelchDb());
                }
                groupProcs.add(proc);
            }
            processors.add(groupProcs);
            wasOpen.add(new boolean[group.channels.size()]);
            openStartMs.add(new long[group.channels.size()]);
        }

        allProcessors = processors;
        allWasOpen = wasOpen;
        allOpenStartMs = openStartMs;
    }

    private void requestGroupSwitch() {
        if (groups.size() <= 1) {
            blocksInGroup = 0;
            return;
        }

        locked = false;
        lockedChannelIdx = -1;
        blocksInGroup = 0;
        displayCursor = 0;
        blocksSinceDisplayStep = 0;
        groupIndex = (groupIndex + 1) % groups.size();

        long centerHz = groups.get(groupIndex).centerHz;
        ExecutorService executor = retuneExecutor;
        if (executor != null) {
            executor.submit(() -> {
                try {
                    device.setCenterFrequency(centerHz);
                } catch (RuntimeException e) {
                    LOG.log(Level.WARNING, "Retune to " + centerHz + " Hz failed", e);
                }
            });
        }

        // Channel processors for the next group are *not* recreated -- they were all built once up front in
        // buildAllProcessors() and keep accumulating their auto-squelch noise-floor estimate across the whole
        // scan session, including every time the loop comes back around to a given group.
    }

    private void onSamples(float[] inPhase, float[] quadrature, int count) {
        if (stopRequested) {
            return;
        }

        ScanGroup group = groups.get(groupIndex);
        List<ChannelProcessor> processors = allProcessors.get(groupIndex);
        boolean[] wasOpen = allWasOpen.get(groupIndex);
        long[] openStartMs = allOpenStartMs.get(groupIndex);

        boolean anyOpen = false;
        int openIdx = -1;

        audioScratch.clear();

        for (int i = 0; i < processors.size(); i++) {
            boolean wantAudio = locked && (i == lockedChannelIdx);
            processors.get(i).process(inPhase, quadrature, count, wantAudio, audioScratch);
            boolean isOpen = processors.get(i).squelchOpen();
            if (isOpen) {
                anyOpen = true;
                if (openIdx < 0) {
                    openIdx = i;
                }
            }

            // Activity log: tracked for every channel in this group, not just the locked/displayed one, so
            // traffic on a channel you're not currently parked on still shows up.
            if (isOpen && !wasOpen[i]) {
                openStartMs[i] = System.currentTimeMillis();
            } else if (!isOpen && wasOpen[i]) {
                long nowMs = System.currentTimeMillis();
                long durationMs = nowMs - openStartMs[i];
                if (durationMs >= MIN_LOGGED_DURATION_MS && activityListener != null) {
                    Frequency freq = group.channels.get(i).frequency;
                    activityListener.onActivity(Instant.ofEpochMilli(openStartMs[i]), freq.getHz(), freq.getLabel(),
                            freq.getModulation(), durationMs);
                }
            }
            wasOpen[i] = isOpen;
        }

        if (locked) {
            // squelchOpen() here reflects this block's freshly-updated state (process() just ran above).
            boolean stillOpen = processors.get(lockedChannelIdx).squelchOpen();
            if (stillOpen) {
                hangBlocks = HANG_BLOCKS;
            } else if (--hangBlocks <= 0) {
                locked = false;
                lockedChannelIdx = -1;
                blocksInGroup = 0;
            }

            // Hang time keeps the receiver parked on this channel so a transmission that resumes after a brief
            // pause doesn't force a full re-scan -- but only send audio to the speaker while squelch is
            // actually open, otherwise the hang period plays raw demodulated noise for up to ~1s after every
            // transmission ends.
            if (audioOutput != null && stillOpen && audioScratch.size() > 0) {
                if (humFilterEnabled) {
                    int desiredHz = humFilterHz;
                    if (desiredHz != humFilterConfiguredHz) {
                        humFilter.configure(48000.0, desiredHz);
                        humFilterConfiguredHz = desiredHz;
                    }
                    humFilter.process(audioScratch.backingArray(), audioScratch.size());
                }
                audioOutput.pushAudio(audioScratch);
            }
        } else if (anyOpen) {
            locked = true;
            lockedChannelIdx = openIdx;
            hangBlocks = HANG_BLOCKS;
            humFilter.reset(); // fresh transmission -- don't carry filter state from a previous one
        } else {
            blocksInGroup++;
            if (blocksInGroup >= DWELL_BLOCKS_IDLE) {
                requestGroupSwitch();
            } else if (!processors.isEmpty() && ++blocksSinceDisplayStep >= DISPLAY_STEP_BLOCKS) {
                blocksSinceDisplayStep = 0;
                displayCursor = (displayCursor + 1) % processors.size();
            }
        }

        publishSnapshot();
    }

    private void publishSnapshot() {
        if (stateHolder == null) {
            return;
        }

        ScanGroup group = groups.get(groupIndex);
        List<ChannelProcessor> processors = allProcessors.get(groupIndex);

        EngineMode mode = locked ? EngineMode.HOLDING : (isExplore ? EngineMode.EXPLORING : EngineMode.SCANNING);
        int idx = locked ? lockedChannelIdx : (group.channels.isEmpty() ? -1 : displayCursor);

        long currentFreqHz = 0;
        String currentLabel = "";
        net.jamesburnettnet.sdrscanner.dsp.Modulation currentModulation = net.jamesburnettnet.sdrscanner.dsp.Modulation.NFM;
        double signalDb = -120.0;
        double squelchThresholdDb = -50.0;
        boolean squelchOpen = false;
        java.util.UUID activeFrequencyId = null;

        if (idx >= 0 && idx < group.channels.size()) {
            Frequency freq = group.channels.get(idx).frequency;
            currentFreqHz = freq.getHz();
            currentLabel = freq.getLabel();
            currentModulation = freq.getModulation();
            signalDb = processors.get(idx).lastPowerDb();
            squelchThresholdDb = processors.get(idx).squelchThresholdDb();
            squelchOpen = processors.get(idx).squelchOpen();
            if (mode == EngineMode.HOLDING) {
                activeFrequencyId = freq.getId();
            }
        }

        stateHolder.publish(new ScannerSnapshot(mode, device != null && device.isOpen(), device != null ? device.getName() : "",
                currentFreqHz, currentLabel, currentModulation, activeFrequencyId, signalDb, squelchThresholdDb,
                squelchOpen, groupIndex, groups.size(), idx, group.channels.size(), 0));
    }
}
