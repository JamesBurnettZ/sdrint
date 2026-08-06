package net.jamesburnettnet.sdrscanner.dsp;

/**
 * Power-based squelch with an optional auto-squelch mode that tracks the
 * channel's noise floor and opens a fixed margin above it, similar to the
 * "auto squelch" found on consumer scanners. Ported line-for-line from the
 * C++ app's Squelch.
 *
 * <p>In auto mode, the margin itself self-adjusts over time:
 * <ul>
 *   <li>If the squelch is chattering (opening/closing rapidly -- the signature of static breaking through right
 *       at the threshold rather than an actual transmission), the margin is nudged up to reject it.</li>
 *   <li>If it's stayed closed for a long stretch with no activity at all, the margin is nudged back down a
 *       little to try to catch weaker transmissions that might not have been breaking squelch.</li>
 * </ul>
 * Tightening reacts quickly (a few chattery seconds); loosening is slow and small, so the margin settles near
 * the tightest setting that doesn't chatter rather than oscillating.
 *
 * <p>None of this applies in manual mode -- a fixed squelch value (e.g. from the Auto Tune measurement) is left
 * exactly as set.
 */
public final class Squelch {
    private static final double HYSTERESIS_DB = 3.0;
    private static final double NOISE_FLOOR_ALPHA = 0.05;

    // update() is called once per wideband capture block (~6.83ms at the engine's 2.4Msps/16384-sample block
    // size), but only while this channel's group is the one currently tuned -- so these windows are in "blocks
    // actually monitored", not wall-clock time.
    private static final int CHATTER_WINDOW_BLOCKS = 220; // ~1.5s of monitoring
    private static final int CHATTER_TRANSITION_THRESHOLD = 4; // >= 2 full open/close cycles in that window
    private static final double MARGIN_STEP_UP_DB = 2.0; // tighten fast when static is detected
    private static final double MARGIN_STEP_DOWN_DB = 1.0; // loosen slowly, avoid re-triggering chatter
    private static final double MARGIN_MAX_DB = 30.0;
    private static final double MARGIN_MIN_DB = 3.0;
    private static final int QUIET_BLOCKS_BEFORE_RELAX = 2930; // ~20s of monitored silence

    private boolean auto = true;
    private double manualThresholdDb = -50.0;
    private double marginDb = 10.0;

    private double noiseFloorDb = -80.0;
    private boolean noiseFloorInitialized;
    private boolean open;

    private int blocksInWindow;
    private int transitionsInWindow;
    private int blocksSinceOpen;

    public void setManual(double thresholdDb) {
        auto = false;
        manualThresholdDb = thresholdDb;
    }

    public void setAuto() {
        setAuto(10.0);
    }

    public void setAuto(double marginDb) {
        auto = true;
        this.marginDb = marginDb;
        blocksInWindow = 0;
        transitionsInWindow = 0;
        blocksSinceOpen = 0;
    }

    public boolean isAuto() {
        return auto;
    }

    public boolean isOpen() {
        return open;
    }

    public double thresholdDb() {
        return auto ? noiseFloorDb + marginDb : manualThresholdDb;
    }

    public double noiseFloorDb() {
        return noiseFloorDb;
    }

    public double marginDb() {
        return marginDb;
    }

    /** Feeds one power reading (dBFS) for this evaluation window; returns true if the squelch is open. */
    public boolean update(double powerDb) {
        double threshold = thresholdDb();

        // Only fold samples into the noise-floor estimate when they look like noise (i.e. we're not currently
        // squelch-open on a real signal), so a long transmission doesn't drag the floor upward.
        if (auto && !open) {
            if (!noiseFloorInitialized) {
                noiseFloorDb = powerDb;
                noiseFloorInitialized = true;
            } else {
                noiseFloorDb = (1.0 - NOISE_FLOOR_ALPHA) * noiseFloorDb + NOISE_FLOOR_ALPHA * powerDb;
            }
        }

        boolean wasOpen = open;
        if (open) {
            if (powerDb < threshold - HYSTERESIS_DB) {
                open = false;
            }
        } else {
            if (powerDb > threshold) {
                open = true;
            }
        }

        if (auto) {
            adaptMargin(wasOpen, open);
        }

        return open;
    }

    private void adaptMargin(boolean wasOpen, boolean nowOpen) {
        if (wasOpen != nowOpen) {
            transitionsInWindow++;
        }

        if (++blocksInWindow >= CHATTER_WINDOW_BLOCKS) {
            if (transitionsInWindow >= CHATTER_TRANSITION_THRESHOLD) {
                // Chattering open/closed rapidly -- that's static breaking through right at the threshold, not
                // a real transmission. Tighten quickly.
                marginDb = Math.min(marginDb + MARGIN_STEP_UP_DB, MARGIN_MAX_DB);
            }
            blocksInWindow = 0;
            transitionsInWindow = 0;
        }

        if (nowOpen) {
            blocksSinceOpen = 0;
        } else if (++blocksSinceOpen >= QUIET_BLOCKS_BEFORE_RELAX) {
            // Long stretch with zero activity: nudge more sensitive to try to catch weaker transmissions. If
            // this overshoots into chattering, the check above will tighten it back up.
            marginDb = Math.max(marginDb - MARGIN_STEP_DOWN_DB, MARGIN_MIN_DB);
            blocksSinceOpen = 0;
        }
    }

    public void reset() {
        noiseFloorInitialized = false;
        open = false;
        blocksInWindow = 0;
        transitionsInWindow = 0;
        blocksSinceOpen = 0;
    }
}
