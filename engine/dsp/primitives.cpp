// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "dsp/primitives.h"

#include <algorithm>

namespace sdrint::dsp {

U8ToComplex::U8ToComplex()
{
    for (int i = 0; i < 256; ++i)
        m_lut[i] = (float(i) - 127.5f) / 127.5f;
}

void Nco::setFrequency(double hz, double sampleRate)
{
    const double w = 2.0 * M_PI * hz / sampleRate;
    m_step = cf(float(std::cos(w)), float(std::sin(w)));
}

void Nco::mix(const cf* in, cf* out, size_t n)
{
    cf p = m_phasor;
    for (size_t i = 0; i < n; ++i) {
        out[i] = in[i] * p;
        p *= m_step;
        if (++m_count == 1024) {   // keep the phasor on the unit circle
            m_count = 0;
            p /= std::abs(p);
        }
    }
    m_phasor = p;
}

namespace {
double blackmanHarris(int i, int n)
{
    const double a0 = 0.35875, a1 = 0.48829, a2 = 0.14128, a3 = 0.01168;
    const double x = 2.0 * M_PI * i / (n - 1);
    return a0 - a1 * std::cos(x) + a2 * std::cos(2 * x) - a3 * std::cos(3 * x);
}
} // namespace

std::vector<float> designLowpass(int numTaps, double cutoffHz, double sampleRate)
{
    std::vector<float> h(static_cast<size_t>(numTaps));
    const double fc = cutoffHz / sampleRate;
    const int m = numTaps - 1;
    double sum = 0;
    for (int i = 0; i < numTaps; ++i) {
        const double t = i - m / 2.0;
        const double sinc = (std::fabs(t) < 1e-12) ? 2.0 * fc : std::sin(2.0 * M_PI * fc * t) / (M_PI * t);
        const double v = sinc * blackmanHarris(i, numTaps);
        h[size_t(i)] = float(v);
        sum += v;
    }
    for (float& v : h)
        v = float(v / sum);
    return h;
}

std::vector<float> designBandpass(int numTaps, double lowHz, double highHz, double sampleRate)
{
    std::vector<float> hi = designLowpass(numTaps, highHz, sampleRate);
    std::vector<float> lo = designLowpass(numTaps, lowHz, sampleRate);
    // scale each low-pass by its passband edge so the difference is a band-pass
    const double fh = 2 * highHz / sampleRate, fl = 2 * lowHz / sampleRate;
    std::vector<float> bp(hi.size());
    for (size_t i = 0; i < hi.size(); ++i)
        bp[i] = float(hi[i] * fh - lo[i] * fl);
    // normalise to unity gain at the band centre
    const double fc = (lowHz + highHz) / 2 / sampleRate;
    double re = 0, im = 0;
    for (size_t i = 0; i < bp.size(); ++i) {
        re += bp[i] * std::cos(2 * M_PI * fc * double(i));
        im += bp[i] * std::sin(2 * M_PI * fc * double(i));
    }
    const double g = std::sqrt(re * re + im * im);
    for (float& v : bp)
        v = float(v / g);
    return bp;
}

void FirDecimator::configure(std::vector<float> taps, int decimation)
{
    m_taps = std::move(taps);
    std::reverse(m_taps.begin(), m_taps.end());
    m_hist.assign(m_taps.size() * 2, cf());
    m_pos = 0;
    m_decim = std::max(1, decimation);
    m_phase = 0;
}

size_t FirDecimator::process(const cf* in, size_t n, cf* out)
{
    const int nt = int(m_taps.size());
    size_t produced = 0;
    for (size_t i = 0; i < n; ++i) {
        m_hist[size_t(m_pos)] = in[i];
        m_hist[size_t(m_pos + nt)] = in[i];
        if (++m_pos == nt)
            m_pos = 0;
        if (++m_phase < m_decim)
            continue;
        m_phase = 0;
        float re = 0, im = 0;
        const cf* h = m_hist.data() + m_pos;   // oldest .. newest
        for (int k = 0; k < nt; ++k) {
            re += h[k].real() * m_taps[size_t(k)];
            im += h[k].imag() * m_taps[size_t(k)];
        }
        out[produced++] = cf(re, im);
    }
    return produced;
}

void FirReal::configure(std::vector<float> taps)
{
    m_taps = std::move(taps);
    m_rtaps.assign(m_taps.rbegin(), m_taps.rend());
    m_hist.assign(m_taps.size() * 2, 0.f);
    m_pos = 0;
}

} // namespace sdrint::dsp
