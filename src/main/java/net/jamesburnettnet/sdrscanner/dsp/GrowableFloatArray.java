package net.jamesburnettnet.sdrscanner.dsp;

import java.util.Arrays;

/** Minimal append-only growable float array, avoiding the boxing of List&lt;Float&gt; on the hot DSP path. */
public final class GrowableFloatArray {
    private float[] data;
    private int size;

    public GrowableFloatArray(int initialCapacity) {
        data = new float[Math.max(initialCapacity, 16)];
    }

    public void clear() {
        size = 0;
    }

    public int size() {
        return size;
    }

    public float get(int index) {
        return data[index];
    }

    public void set(int index, float value) {
        data[index] = value;
    }

    /** Backing array; only indices [0, size()) are valid. Exposed so callers (e.g. an in-place filter) can avoid a copy. */
    public float[] backingArray() {
        return data;
    }

    public void append(float value) {
        if (size == data.length) {
            data = Arrays.copyOf(data, data.length * 2);
        }
        data[size++] = value;
    }

    /** Returns a right-sized copy of the appended values. */
    public float[] toArray() {
        return Arrays.copyOf(data, size);
    }
}
