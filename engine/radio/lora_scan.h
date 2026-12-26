// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Finds LoRa in a sweep step's samples without knowing its settings: any
// spreading factor (7 to 12) and bandwidth (62.5, 125, 250, 500 kHz),
// anywhere in the dongle's 2 MHz.
//
// A LoRa symbol is a chirp whose frequency rises at k = B^2 / 2^SF Hz/s.
// Multiplied by a falling chirp of the same rate ("dechirped") it becomes one
// tone, so an FFT gathers its whole energy into one bin: 2^SF times above
// the noise, which finds it even below the noise floor. A carrier, voice or
// FSK is smeared over many bins instead, and it looks the same dechirped by
// a rising chirp, which a LoRa upchirp does not: that tells them apart.
//
// Rates B^2/2^SF are powers of two of one another, and several settings
// share one (125 kHz SF7 = 250 kHz SF9 = 500 kHz SF11). The tones of the
// symbols lie in the signal's band, and its width in the spectrum then tells
// those apart.
#pragma once

#include "dsp/fft.h"

#include <QMetaType>
#include <QString>
#include <memory>
#include <vector>

namespace sdrint::radio {

struct LoraDetection {
    double freqHz = 0;       // centre of the channel, snapped to a known channel plan when near one
    double bandwidth = 0;    // Hz
    int sf = 0;
    double snrDb = 0;        // in the channel's bandwidth (may be below 0)
    double ratio = 0;        // peak over mean of the dechirped spectrum, best window
    int windows = 0;         // windows in which it was seen
    QString plan;            // "LoRaWAN uplink", "Meshtastic LongFast", "MeshCore", or empty
};

// Frequencies where LoRa is used: 433, 863-870 and 902-928 MHz.
bool inLoraBand(double hz);
bool overlapsLoraBand(double loHz, double hiHz);

// The channel plan a detection fits ("LoRaWAN uplink", "Meshtastic LongFast",
// ...), and the plan's exact frequency in *snapped. Empty when none fits.
QString loraPlan(double hz, double bandwidth, int sf, double* snapped = nullptr);

// "LoRa SF11, 250 kHz"
QString loraModulation(int sf, double bandwidth);

class LoraScanner {
public:
    explicit LoraScanner(double sampleRate);
    ~LoraScanner();
    double sampleRate() const { return m_fs; }
    // x: DC-free samples around centerHz. Strongest first.
    std::vector<LoraDetection> scan(const std::complex<float>* x, size_t n, double centerHz);

    static constexpr double kRatio = 25;   // peak over mean that a window needs (noise alone: about 10)

private:
    struct Rate;
    // peak over mean of the window at x dechirped by ref; the spectrum stays in m_work
    double look(const Rate& r, const std::complex<float>* x, const std::vector<std::complex<float>>& ref, int* bin,
                double* mean = nullptr);
    std::vector<std::vector<std::unique_ptr<Rate>>> m_rates;   // by chirp rate
    double m_fs;
    std::unique_ptr<dsp::Fft> m_psdFft;
    std::vector<std::complex<float>> m_work;
    std::vector<float> m_win;
};

} // namespace sdrint::radio
Q_DECLARE_METATYPE(sdrint::radio::LoraDetection)
