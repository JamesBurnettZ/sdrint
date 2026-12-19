// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Signal synthesizers used by the tests, the self test and --simulate.
// They only ever produce samples in memory (or files); nothing here is
// connected to a radio, and SDRInt contains no transmit code.
#pragma once

#include "dsp/fft.h"

#include <QByteArray>
#include <cmath>
#include <cstdint>
#include <vector>

namespace sdrint::sim {

using dsp::cf;

// Fast deterministic random numbers (xorshift64*), with Gaussian samples.
class Rng {
public:
    explicit Rng(uint64_t seed = 0x5DEECE66DULL) : m_s(seed ? seed : 1) {}
    uint64_t next()
    {
        m_s ^= m_s >> 12;
        m_s ^= m_s << 25;
        m_s ^= m_s >> 27;
        return m_s * 2685821657736338717ULL;
    }
    double uniform() { return double(next() >> 11) * (1.0 / 9007199254740992.0); }
    double uniform(double a, double b) { return a + (b - a) * uniform(); }
    float gauss()
    {
        if (m_haveSpare) {
            m_haveSpare = false;
            return m_spare;
        }
        double u, v, s;
        do {
            u = uniform() * 2 - 1;
            v = uniform() * 2 - 1;
            s = u * u + v * v;
        } while (s >= 1 || s == 0);
        const double f = std::sqrt(-2.0 * std::log(s) / s);
        m_spare = float(v * f);
        m_haveSpare = true;
        return float(u * f);
    }

private:
    uint64_t m_s;
    bool m_haveSpare = false;
    float m_spare = 0;
};

// ---- APRS / AFSK ----------------------------------------------------------

// Phase-continuous Bell 202 audio for a line-bit (tone) sequence.
std::vector<float> afskAudio(const std::vector<uint8_t>& tones, double sampleRate, double amplitude = 0.5,
                             double toneOffsetHz = 0.0, double baud = 1200.0);
// Audio for a complete AX.25 frame (without FCS): FCS, HDLC flags, NRZI, AFSK.
std::vector<float> aprsFrameAudio(const QByteArray& frameNoFcs, double sampleRate, double amplitude = 0.5,
                                  double toneOffsetHz = 0.0);

// FM modulator: audio (already at outRate) -> complex baseband with the
// carrier at carrierOffsetHz. phase is carried across calls.
void fmModulate(const float* audio, size_t n, double sampleRate, double deviationHz, double carrierOffsetHz,
                float amplitude, cf* out, double& phase);

// ---- ADS-B / Mode S ----------------------------------------------------------

// Number of 2 MS/s samples of a Mode S frame including the 8 us preamble.
inline int modesFrameSamples(int bits) { return 16 + 2 * bits; }
// Adds a pulse-position-modulated Mode S frame (2 MS/s) to out, starting at
// out[0], with the given carrier amplitude and phase.
void addModesFrame(const uint8_t* msg, int bits, float amplitude, float phase, cf* out);

// ---- common -----------------------------------------------------------------

void addNoise(cf* x, size_t n, float sigma, Rng& rng);
// Quantise to RTL-SDR style unsigned 8-bit interleaved I/Q.
void toU8(const cf* x, size_t n, uint8_t* out);

} // namespace sdrint::sim
