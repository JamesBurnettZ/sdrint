// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Small DSP building blocks. All of them work on caller-owned buffers and
// allocate only when (re)configured, never per sample.
#pragma once

#include "dsp/fft.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace sdrint::dsp {

// 8-bit unsigned interleaved I/Q (RTL-SDR format) to complex float in [-1, 1].
class U8ToComplex {
public:
    U8ToComplex();
    void convert(const uint8_t* iq, size_t pairs, cf* out) const
    {
        for (size_t i = 0; i < pairs; ++i)
            out[i] = cf(m_lut[iq[2 * i]], m_lut[iq[2 * i + 1]]);
    }

private:
    float m_lut[256];
};

// Numerically controlled oscillator / complex frequency shifter.
class Nco {
public:
    void setFrequency(double hz, double sampleRate);
    // out[i] = in[i] * exp(j*phase)  (shifts the spectrum up by hz)
    void mix(const cf* in, cf* out, size_t n);
    void reset() { m_phasor = cf(1, 0); }

private:
    cf m_phasor{1, 0};
    cf m_step{1, 0};
    int m_count = 0;
};

// Single-pole DC blocker: y[n] = x[n] - x[n-1] + a*y[n-1]
class DcBlocker {
public:
    explicit DcBlocker(float a = 0.9995f) : m_a(a) {}
    void process(cf* x, size_t n)
    {
        for (size_t i = 0; i < n; ++i) {
            const cf y = x[i] - m_x1 + m_a * m_y1;
            m_x1 = x[i];
            m_y1 = y;
            x[i] = y;
        }
    }
    void reset() { m_x1 = m_y1 = cf(); }

private:
    float m_a;
    cf m_x1, m_y1;
};

// Windowed-sinc low-pass design (Blackman-Harris window), unity DC gain.
// cutoff is in Hz (the -6 dB point), numTaps should be odd.
std::vector<float> designLowpass(int numTaps, double cutoffHz, double sampleRate);
// Band-pass (difference of two low-passes).
std::vector<float> designBandpass(int numTaps, double lowHz, double highHz, double sampleRate);

// FIR filter with integer decimation for complex samples (real taps).
class FirDecimator {
public:
    void configure(std::vector<float> taps, int decimation);
    // Returns the number of output samples written to out.
    size_t process(const cf* in, size_t n, cf* out);
    int decimation() const { return m_decim; }

private:
    std::vector<float> m_taps;
    std::vector<cf> m_hist;   // doubled delay line
    int m_pos = 0;
    int m_decim = 1;
    int m_phase = 0;
};

// Real-valued FIR filter (no decimation).
class FirReal {
public:
    void configure(std::vector<float> taps);
    float step(float x)
    {
        const int n = int(m_taps.size());
        m_hist[size_t(m_pos)] = x;
        m_hist[size_t(m_pos + n)] = x;
        if (++m_pos == n)
            m_pos = 0;
        const float* h = m_hist.data() + m_pos;
        float acc = 0;
        for (int k = 0; k < n; ++k)
            acc += h[k] * m_rtaps[size_t(k)];
        return acc;
    }
    bool empty() const { return m_taps.empty(); }

private:
    std::vector<float> m_taps, m_rtaps;
    std::vector<float> m_hist;
    int m_pos = 0;
};

// FM discriminator: phase difference of consecutive complex samples,
// scaled so that a deviation of deviationHz gives +-1.0.
class FmDiscriminator {
public:
    void configure(double sampleRate, double deviationHz)
    {
        m_scale = float(sampleRate / (2.0 * M_PI * deviationHz));
    }
    void process(const cf* in, size_t n, float* out)
    {
        for (size_t i = 0; i < n; ++i) {
            const cf d = in[i] * std::conj(m_prev);
            out[i] = std::atan2(d.imag(), d.real()) * m_scale;
            m_prev = in[i];
        }
    }

private:
    cf m_prev{1, 0};
    float m_scale = 1;
};

} // namespace sdrint::dsp
