// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "dsp/channelizer.h"

#include <cmath>

namespace sdrint::dsp {

void OlsChannelizer::configure(double sampleRate, int fftSize, int filterTaps)
{
    m_rate = sampleRate;
    m_n = Fft::isPowerOfTwo(fftSize) ? fftSize : 4096;
    m_taps = std::clamp(filterTaps | 1, 3, m_n / 2 + 1);
    m_fft = std::make_unique<Fft>(m_n);
    m_buf.assign(size_t(m_n), cf());
    m_spec.assign(size_t(m_n), cf());
    reset();
}

void OlsChannelizer::reset()
{
    std::fill(m_buf.begin(), m_buf.end(), cf());
    m_fill = m_taps - 1;   // the first block starts after silence
    m_blocks = 0;
}

bool OlsChannel::configure(const OlsChannelizer& c, double offsetHz, double cutoffHz, int decimation)
{
    m_n = c.fftSize();
    const int taps = c.filterTaps();
    if (decimation < 1 || m_n % decimation || (taps - 1) % decimation || c.hop() % decimation)
        return false;
    m_d = decimation;
    m_m = m_n / m_d;
    m_outRate = c.sampleRate() / m_d;
    // valid overlap-save outputs: full-rate indices taps-1 .. n-1
    m_skip = (taps - 1) / m_d;
    m_valid = c.hop() / m_d;

    // the filter's frequency response at the M bins around 0
    std::vector<float> h = designLowpass(taps, cutoffHz, c.sampleRate());
    std::vector<cf> hf(static_cast<size_t>(m_n));
    for (int i = 0; i < taps; ++i)
        hf[size_t(i)] = cf(h[size_t(i)], 0);
    Fft(m_n).forward(hf.data());
    m_resp.assign(size_t(m_m), cf());
    const float scale = 1.0f / float(m_n);   // inverse FFT normalisation
    for (int m = -m_m / 2; m < m_m / 2; ++m)
        m_resp[size_t((m + m_m) % m_m)] = hf[size_t((m + m_n) % m_n)] * scale;

    // nearest bin, and the rest of the offset for a small mixer at the output rate
    const double bin = c.binHz();
    const long kc = std::lround(offsetHz / bin);
    m_kc = int(((kc % m_n) + m_n) % m_n);
    m_residual.reset();
    m_residual.setFrequency(-(offsetHz - double(kc) * bin), m_outRate);

    // Taking bins from kc shifts every block by its own start time: undo the
    // phase jump between blocks, exp(-j 2 pi kc hop / n) per block.
    const double w = -2.0 * M_PI * double(m_kc) * double(c.hop()) / double(m_n);
    m_rotStep = cf(float(std::cos(w)), float(std::sin(w)));
    m_rot = cf(1, 0);
    m_blocksSinceNorm = 0;
    m_work.assign(size_t(m_m), cf());
    m_ifft = std::make_unique<Fft>(m_m);
    return true;
}

void OlsChannel::extract(const OlsChannelizer& c, cf* out)
{
    const std::vector<cf>& x = c.spectrum();
    // conj -> forward FFT -> conj is the inverse FFT
    const float* xf = reinterpret_cast<const float*>(x.data());
    const float* rf = reinterpret_cast<const float*>(m_resp.data());
    float* wf = reinterpret_cast<float*>(m_work.data());
    auto take = [&](int bin, int at, int count) {   // consecutive bins
        const float* __restrict in = xf + 2 * bin;
        const float* __restrict h = rf + 2 * at;
        float* __restrict o = wf + 2 * at;
        for (int i = 0; i < count; ++i) {
            o[2 * i] = in[2 * i] * h[2 * i] - in[2 * i + 1] * h[2 * i + 1];
            o[2 * i + 1] = -(in[2 * i] * h[2 * i + 1] + in[2 * i + 1] * h[2 * i]);
        }
    };
    for (int half = 0; half < 2; ++half) {   // bins kc.., then ..kc-1, each in up to two parts around the ends
        const int at = half ? m_m / 2 : 0;
        const int bin = (m_kc - half * (m_m / 2) + m_n) % m_n;
        const int first = std::min(m_m / 2, m_n - bin);
        take(bin, at, first);
        if (first < m_m / 2)
            take(0, at + first, m_m / 2 - first);
    }
    m_ifft->forward(m_work.data());
    for (int i = 0; i < m_valid; ++i)
        out[i] = std::conj(m_work[size_t(m_skip + i)]) * m_rot;
    m_rot *= m_rotStep;
    if (++m_blocksSinceNorm == 256) {
        m_blocksSinceNorm = 0;
        m_rot /= std::abs(m_rot);
    }
    m_residual.mix(out, out, size_t(m_valid));
}

} // namespace sdrint::dsp
