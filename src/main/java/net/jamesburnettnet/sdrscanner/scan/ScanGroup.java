package net.jamesburnettnet.sdrscanner.scan;

import java.util.ArrayList;
import java.util.List;

import net.jamesburnettnet.sdrscanner.dsp.ChannelProcessor;
import net.jamesburnettnet.sdrscanner.model.Frequency;

/**
 * A set of frequencies close enough together to be captured in a single
 * wideband RTL-SDR tune, so the scan engine can check squelch on all of
 * them simultaneously from one capture instead of retuning per-frequency.
 * Ported from the C++ app's ScanGroup / ScanGrouping::buildGroups.
 */
public final class ScanGroup {
    /**
     * Usable half-bandwidth around a group's center frequency. Kept below the full Nyquist width (1.2MHz) to
     * leave margin for channel filter roll-off and RTL-SDR edge-of-band artifacts.
     */
    public static final long USABLE_HALF_SPAN_HZ = 1_000_000L;

    public final long centerHz;
    public final List<GroupChannel> channels;

    private ScanGroup(long centerHz, List<GroupChannel> channels) {
        this.centerHz = centerHz;
        this.channels = channels;
    }

    /**
     * Greedily groups a list of enabled frequencies into ScanGroups whose channels all fit within
     * USABLE_HALF_SPAN_HZ of a common center frequency, suitable for one wideband capture per group. Device
     * sample rate is {@link ChannelProcessor#DEVICE_SAMPLE_RATE_HZ}, chosen so that decimating by 50 lands
     * exactly on a 48kHz audio/channel rate.
     */
    public static List<ScanGroup> buildGroups(List<Frequency> frequencies) {
        List<Frequency> sorted = new ArrayList<>(frequencies);
        sorted.sort((a, b) -> Long.compare(a.getHz(), b.getHz()));

        List<ScanGroup> groups = new ArrayList<>();
        int i = 0;
        while (i < sorted.size()) {
            long minHz = sorted.get(i).getHz();
            long maxHz = sorted.get(i).getHz();
            int j = i;

            // Greedily extend the group while every member stays within the usable span of the eventual center.
            while (j + 1 < sorted.size()) {
                long candidateMax = sorted.get(j + 1).getHz();
                long span = candidateMax - minHz;
                if (span > 2 * USABLE_HALF_SPAN_HZ) {
                    break;
                }
                maxHz = candidateMax;
                j++;
            }

            long centerHz = (minHz + maxHz) / 2;
            List<GroupChannel> channels = new ArrayList<>(j - i + 1);
            for (int k = i; k <= j; k++) {
                Frequency freq = sorted.get(k);
                channels.add(new GroupChannel(freq, freq.getHz() - centerHz));
            }
            groups.add(new ScanGroup(centerHz, channels));
            i = j + 1;
        }

        return groups;
    }
}
