package net.jamesburnettnet.sdrscanner.audio;

/**
 * Fixed-capacity circular byte buffer. Writes beyond capacity drop the
 * oldest bytes (matching the C++ app's AudioRingBuffer, which trims from
 * the front rather than growing unbounded), bounding worst-case audio
 * latency to the buffer's time-equivalent duration.
 */
final class ByteRingBuffer {
    private final byte[] data;
    private int head; // index of the oldest byte
    private int size;

    ByteRingBuffer(int capacity) {
        data = new byte[capacity];
    }

    synchronized void clear() {
        head = 0;
        size = 0;
    }

    /** Appends {@code length} bytes from {@code src}, dropping the oldest buffered bytes if this exceeds capacity. */
    synchronized void write(byte[] src, int length) {
        if (length >= data.length) {
            // The new data alone exceeds capacity -- just keep its tail.
            int offset = length - data.length;
            System.arraycopy(src, offset, data, 0, data.length);
            head = 0;
            size = data.length;
            return;
        }

        int spaceNeeded = size + length - data.length;
        if (spaceNeeded > 0) {
            head = (head + spaceNeeded) % data.length;
            size -= spaceNeeded;
        }

        int writeStart = (head + size) % data.length;
        int firstRun = Math.min(length, data.length - writeStart);
        System.arraycopy(src, 0, data, writeStart, firstRun);
        if (firstRun < length) {
            System.arraycopy(src, firstRun, data, 0, length - firstRun);
        }
        size += length;
    }

    /**
     * Fills {@code dest} with up to {@code dest.length} buffered bytes (removing them), then pads any remaining
     * tail with silence (zero bytes) so playback never stalls when the buffer runs dry.
     */
    synchronized void readOrSilence(byte[] dest) {
        int available = Math.min(size, dest.length);
        int firstRun = Math.min(available, data.length - head);
        System.arraycopy(data, head, dest, 0, firstRun);
        if (firstRun < available) {
            System.arraycopy(data, 0, dest, firstRun, available - firstRun);
        }
        head = (head + available) % data.length;
        size -= available;

        if (available < dest.length) {
            java.util.Arrays.fill(dest, available, dest.length, (byte) 0);
        }
    }
}
