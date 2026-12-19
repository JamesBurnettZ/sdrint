// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Bell 202 AFSK (1200 baud, mark 1200 Hz, space 2200 Hz) demodulator.
#pragma once

#include "aprs/ax25.h"
#include "dsp/primitives.h"

#include <vector>

namespace sdrint::aprs {

struct AfskConfig {
    double sampleRate = 48000;
    double markHz = 1200;
    double spaceHz = 2200;
    double baud = 1200;
    bool prefilter = false;      // band-pass 900..2500 Hz before the correlators
    float spaceGain = 1.0f;      // compensates de-emphasis / pre-emphasis "twist"
    float pllLockedInertia = 0.89f;
    float pllSearchInertia = 0.74f;
};

// Correlator demodulator: mixes the audio with mark and space local
// oscillators, integrates over one bit time (sliding window) and compares the
// tone energies. A digital PLL recovers the bit clock from the transitions;
// bits go to an HDLC decoder.
class AfskDemodulator {
public:
    explicit AfskDemodulator(const AfskConfig& cfg = {});
    void configure(const AfskConfig& cfg);
    const AfskConfig& config() const { return m_cfg; }

    void process(const float* audio, size_t n);
    HdlcDecoder& hdlc() { return m_hdlc; }

private:
    AfskConfig m_cfg;
    dsp::FirReal m_pre;
    int m_window = 40;
    // oscillators
    dsp::cf m_markPh{1, 0}, m_markStep{1, 0};
    dsp::cf m_spacePh{1, 0}, m_spaceStep{1, 0};
    // sliding correlator sums (mark I/Q, space I/Q)
    std::vector<dsp::cf> m_markRing, m_spaceRing;
    dsp::cf m_markSum, m_spaceSum;
    int m_ringPos = 0;
    int m_renorm = 0;
    // clock recovery
    int32_t m_pll = 0;
    int32_t m_pllStep = 0;
    float m_prevDemod = 0;
    HdlcDecoder m_hdlc;
};

} // namespace sdrint::aprs
