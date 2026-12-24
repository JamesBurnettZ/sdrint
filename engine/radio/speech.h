// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Is somebody talking? An open squelch says only that a signal is there: it
// may be a voice, or a carrier held open with nobody speaking, a tone, a
// strong burst of noise. Speech comes and goes with its syllables, several
// times a second, with pauses between words; the others stay level. So the
// audio of a transmission (FM or AM, 300 - 3000 Hz) is measured in 20 ms
// frames, and how much its loudness varies tells them apart.
#pragma once

#include "decode/decoder.h"

#include <vector>

namespace sdrint::radio {

class SpeechMeter {
public:
    SpeechMeter();
    void reset();   // a new transmission
    // A block of the signal (its narrow tap); only the frames while the
    // squelch is open count.
    void feed(const decode::TapBlock& b, bool am);

    struct Result {
        bool known = false;     // enough of it was measured
        bool speech = false;
        double spreadDb = 0;    // standard deviation of the frames' loudness
        double rangeDb = 0;     // between the loud and the quiet tenth of them
        int frames = 0;
    };
    Result result() const;

    static constexpr int kDecimation = 8;          // 64 kHz -> 8 kHz
    static constexpr int kFrame = 160;             // 20 ms at 8 kHz
    static constexpr int kMinFrames = 25;          // half a second
    static constexpr double kMinSpreadDb = 4.0, kMinRangeDb = 12.0;

private:
    std::vector<float> m_taps, m_ring;
    size_t m_pos = 0;
    int m_phase = 0;
    dsp::cf m_prev{1, 0};
    double m_dc = 0;   // the carrier (AM) or a frequency error (FM): taken away first
    double m_acc = 0;
    int m_n = 0;
    int m_skip = 0;
    static constexpr int kSettleFrames = 5;
    std::vector<float> m_framesDb;
};

} // namespace sdrint::radio
