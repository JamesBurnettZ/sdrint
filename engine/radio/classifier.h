// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Guesses a signal's modulation from its samples: an unmodulated carrier, AM,
// FM voice, or digital (FSK, with the symbol rate). A guess is all it is; what a
// decoder recognises counts for more.
#pragma once

#include "decode/decoder.h"

#include <QString>
#include <vector>

namespace sdrint::radio {

struct Modulation {
    QString name;          // "Carrier", "AM", "FM", "FSK 4800 Bd"; empty: not enough signal yet
    bool digital = false;
    int baud = 0;
};

class Classifier {
public:
    void reset();
    void feed(const decode::TapBlock& b, int baud);   // baud: what the decoder measured, 0: none
    const Modulation& result() const { return m_result; }

private:
    void judge(int baud);
    std::vector<dsp::cf> m_x;   // at 64 kHz
    Modulation m_result;
    int m_votes[4] = {};        // carrier, AM, FM, digital
    int m_baud = 0;
    qint64 m_skip = 0;          // samples before the next look
};

// Sweeps: one signal in a spectrum.
struct Peak {
    double freqHz = 0;
    double widthHz = 0;
    double snrDb = 0;
};
// db: power per bin, lowest frequency first. Finds what stands thresholdDb
// above the noise around it, strongest first.
std::vector<Peak> findPeaks(const float* db, int n, double firstHz, double binHz, double thresholdDb);
// The nearest channel frequency (2.5, 6.25 or, for FM broadcast, 100 kHz raster).
double snapFrequency(double hz, double widthHz);

// A narrow line at a multiple of the dongle's own 28.8 MHz clock.
bool isDongleSpur(double hz, double widthHz);

} // namespace sdrint::radio
