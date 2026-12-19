// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "aprs/afsk_demod.h"

#include <cmath>

namespace sdrint::aprs {

using dsp::cf;

AfskDemodulator::AfskDemodulator(const AfskConfig& cfg) { configure(cfg); }

void AfskDemodulator::configure(const AfskConfig& cfg)
{
    m_cfg = cfg;
    const double fs = cfg.sampleRate;
    m_window = std::max(4, int(std::lround(fs / cfg.baud)));
    m_markRing.assign(size_t(m_window), cf());
    m_spaceRing.assign(size_t(m_window), cf());
    m_markSum = m_spaceSum = cf();
    m_ringPos = 0;
    const double wm = 2 * M_PI * cfg.markHz / fs, ws = 2 * M_PI * cfg.spaceHz / fs;
    m_markStep = cf(float(std::cos(wm)), float(-std::sin(wm)));
    m_spaceStep = cf(float(std::cos(ws)), float(-std::sin(ws)));
    m_markPh = m_spacePh = cf(1, 0);
    m_pllStep = int32_t(std::llround(4294967296.0 * cfg.baud / fs));
    m_pll = 0;
    if (cfg.prefilter) {
        int taps = int(std::lround(fs / cfg.baud * 2.5)) | 1;
        m_pre.configure(dsp::designBandpass(taps, 900, 2500, fs));
    } else {
        m_pre.configure({});
    }
    m_hdlc.reset();
}

void AfskDemodulator::process(const float* audio, size_t n)
{
    const bool pre = !m_pre.empty();
    for (size_t i = 0; i < n; ++i) {
        const float x = pre ? m_pre.step(audio[i]) : audio[i];

        const cf mk = x * m_markPh;
        const cf sp = x * m_spacePh;
        m_markPh *= m_markStep;
        m_spacePh *= m_spaceStep;

        cf& om = m_markRing[size_t(m_ringPos)];
        cf& os = m_spaceRing[size_t(m_ringPos)];
        m_markSum += mk - om;
        m_spaceSum += sp - os;
        om = mk;
        os = sp;
        if (++m_ringPos == m_window)
            m_ringPos = 0;

        if (++m_renorm == 4096) {    // bound rounding drift
            m_renorm = 0;
            m_markPh /= std::abs(m_markPh);
            m_spacePh /= std::abs(m_spacePh);
            cf ms, ss;
            for (int k = 0; k < m_window; ++k) {
                ms += m_markRing[size_t(k)];
                ss += m_spaceRing[size_t(k)];
            }
            m_markSum = ms;
            m_spaceSum = ss;
        }

        const float m = std::abs(m_markSum);
        const float s = std::abs(m_spaceSum) * m_cfg.spaceGain;
        const float demod = (m - s) / (m + s + 1e-9f);

        // digital PLL: sample when the accumulator wraps from + to -
        const int32_t prev = m_pll;
        m_pll = int32_t(uint32_t(m_pll) + uint32_t(m_pllStep));
        if (prev > 0 && m_pll < 0)
            m_hdlc.pushLineBit(demod > 0 ? 1 : 0);
        if ((demod > 0) != (m_prevDemod > 0)) {
            const float inertia = m_hdlc.inFrame() ? m_cfg.pllLockedInertia : m_cfg.pllSearchInertia;
            m_pll = int32_t(float(m_pll) * inertia);
        }
        m_prevDemod = demod;
    }
}

} // namespace sdrint::aprs
