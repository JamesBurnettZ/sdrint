package net.jamesburnettnet.sdrscanner.scan;

import net.jamesburnettnet.sdrscanner.model.Frequency;

/** One channel within a capture group: a Frequency plus its offset (Hz) from the group's tuned center frequency. */
public final class GroupChannel {
    public final Frequency frequency;
    /** frequency.getHz() - group center; can be negative. */
    public final long offsetHz;

    public GroupChannel(Frequency frequency, long offsetHz) {
        this.frequency = frequency;
        this.offsetHz = offsetHz;
    }
}
