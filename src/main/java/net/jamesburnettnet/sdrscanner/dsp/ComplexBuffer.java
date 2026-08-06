package net.jamesburnettnet.sdrscanner.dsp;

import java.util.Arrays;

/**
 * Growable buffer of parallel in-phase/quadrature float arrays, standing in
 * for the C++ app's {@code std::vector<std::complex<float>>}. FIR
 * coefficients throughout this package are real-valued, so a complex FIR
 * decomposes into two independent real FIRs -- keeping I/Q as parallel
 * arrays (matching sdrtrunk's dsp package convention) avoids allocating a
 * complex value object per sample.
 */
public final class ComplexBuffer {
    private float[] i;
    private float[] q;
    private int size;

    public ComplexBuffer(int initialCapacity) {
        int capacity = Math.max(initialCapacity, 16);
        i = new float[capacity];
        q = new float[capacity];
    }

    public void clear() {
        size = 0;
    }

    public int size() {
        return size;
    }

    public float i(int index) {
        return i[index];
    }

    public float q(int index) {
        return q[index];
    }

    /** Backing in-phase array; only indices [0, size()) are valid. Exposed to avoid a per-call copy on the hot path. */
    public float[] iArray() {
        return i;
    }

    /** Backing quadrature array; only indices [0, size()) are valid. Exposed to avoid a per-call copy on the hot path. */
    public float[] qArray() {
        return q;
    }

    public void append(float sampleI, float sampleQ) {
        if (size == i.length) {
            int newCapacity = i.length * 2;
            i = Arrays.copyOf(i, newCapacity);
            q = Arrays.copyOf(q, newCapacity);
        }
        i[size] = sampleI;
        q[size] = sampleQ;
        size++;
    }
}
