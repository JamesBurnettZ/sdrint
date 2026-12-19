// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "sim/signal_synth.h"

#include "aprs/ax25.h"

#include <algorithm>

namespace sdrint::sim {

std::vector<float> afskAudio(const std::vector<uint8_t>& tones, double fs, double amplitude, double toneOffsetHz,
                             double baud)
{
    const double samplesPerBit = fs / baud;
    const size_t total = size_t(std::ceil(tones.size() * samplesPerBit));
    std::vector<float> out;
    out.reserve(total);
    double phase = 0;
    for (size_t i = 0; i < total; ++i) {
        const size_t bit = std::min(tones.size() - 1, size_t(double(i) / samplesPerBit));
        const double f = (tones[bit] ? 1200.0 : 2200.0) + toneOffsetHz;
        phase += 2 * M_PI * f / fs;
        if (phase > 2 * M_PI)
            phase -= 2 * M_PI;
        out.push_back(float(amplitude * std::sin(phase)));
    }
    return out;
}

std::vector<float> aprsFrameAudio(const QByteArray& frameNoFcs, double fs, double amplitude, double toneOffsetHz)
{
    const std::vector<uint8_t> tones = aprs::hdlcEncode(aprs::appendFcs(frameNoFcs), 40, 6);
    return afskAudio(tones, fs, amplitude, toneOffsetHz);
}

void fmModulate(const float* audio, size_t n, double fs, double deviationHz, double carrierOffsetHz, float amplitude,
                cf* out, double& phase)
{
    for (size_t i = 0; i < n; ++i) {
        phase += 2 * M_PI * (carrierOffsetHz + deviationHz * audio[i]) / fs;
        if (phase > M_PI)
            phase -= 2 * M_PI;
        else if (phase < -M_PI)
            phase += 2 * M_PI;
        out[i] += cf(float(amplitude * std::cos(phase)), float(amplitude * std::sin(phase)));
    }
}

void addModesFrame(const uint8_t* msg, int bits, float amplitude, float phase, cf* out)
{
    const cf a(amplitude * std::cos(phase), amplitude * std::sin(phase));
    // preamble: pulses at 0, 1.0, 3.5 and 4.5 us (samples 0, 2, 7, 9)
    for (int s : {0, 2, 7, 9})
        out[s] += a;
    for (int i = 0; i < bits; ++i) {
        const int bit = (msg[i / 8] >> (7 - i % 8)) & 1;
        out[16 + 2 * i + (bit ? 0 : 1)] += a;
    }
}

void addNoise(cf* x, size_t n, float sigma, Rng& rng)
{
    for (size_t i = 0; i < n; ++i)
        x[i] += cf(sigma * rng.gauss(), sigma * rng.gauss());
}

void toU8(const cf* x, size_t n, uint8_t* out)
{
    for (size_t i = 0; i < n; ++i) {
        const float re = std::clamp(x[i].real() * 127.5f + 127.5f, 0.f, 255.f);
        const float im = std::clamp(x[i].imag() * 127.5f + 127.5f, 0.f, 255.f);
        out[2 * i] = uint8_t(std::lround(re));
        out[2 * i + 1] = uint8_t(std::lround(im));
    }
}

} // namespace sdrint::sim
