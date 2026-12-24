// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "radio/speech.h"

#include "dsp/primitives.h"

#include <algorithm>
#include <cmath>

namespace sdrint::radio {

SpeechMeter::SpeechMeter() : m_taps(dsp::designBandpass(127, 300, 3000, decode::TapBlock::kNarrowRate))
{
    reset();
}

void SpeechMeter::reset()
{
    m_ring.assign(m_taps.size(), 0.f);
    m_pos = 0;
    m_phase = 0;
    m_prev = {1, 0};
    m_dc = 0;
    m_acc = 0;
    m_n = 0;
    m_framesDb.clear();
    m_skip = kSettleFrames;
}

void SpeechMeter::feed(const decode::TapBlock& b, bool am)
{
    if (b.narrow.empty())
        return;
    const size_t L = m_taps.size();
    for (const dsp::cf& x : b.narrow) {
        float a;
        if (am) {
            a = std::abs(x);
        } else {
            const dsp::cf d = x * std::conj(m_prev);
            a = std::atan2(d.imag(), d.real());
        }
        m_prev = x;
        m_dc += (a - m_dc) * (1.0 / 1024);   // about 10 Hz
        m_ring[m_pos] = float(a - m_dc);
        m_pos = (m_pos + 1) % L;
        if (++m_phase < kDecimation)
            continue;
        m_phase = 0;
        double y = 0;   // the band-pass, at 8 kHz
        for (size_t k = 0; k < L; ++k)
            y += m_taps[k] * m_ring[(m_pos + k) % L];
        m_acc += y * y;
        if (++m_n < kFrame)
            continue;
        if (m_skip > 0)
            --m_skip;   // the DC blocker settling at the start
        else if (b.open)
            m_framesDb.push_back(float(10 * std::log10(m_acc / kFrame + 1e-12)));
        m_acc = 0;
        m_n = 0;
    }
}

SpeechMeter::Result SpeechMeter::result() const
{
    Result r;
    r.frames = int(m_framesDb.size());
    if (r.frames < kMinFrames)
        return r;
    r.known = true;
    double mean = 0;
    for (float v : m_framesDb)
        mean += v;
    mean /= r.frames;
    double var = 0;
    for (float v : m_framesDb)
        var += (v - mean) * (v - mean);
    r.spreadDb = std::sqrt(var / r.frames);
    std::vector<float> s = m_framesDb;
    std::sort(s.begin(), s.end());
    r.rangeDb = s[size_t(r.frames * 9 / 10)] - s[size_t(r.frames / 10)];
    r.speech = r.spreadDb >= kMinSpreadDb && r.rangeDb >= kMinRangeDb;
    return r;
}

} // namespace sdrint::radio
