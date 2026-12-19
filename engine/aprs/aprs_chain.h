// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Complete APRS receive chain:
//   u8 IQ @ 240 kS/s (hardware tuned to target + offset)
//   -> DC blocker -> digital shift by +offset (target to 0 Hz) -> spectrum tap
//   -> 12.5 kHz windowed-sinc channel filter + decimation to 48 kS/s
//   -> FM discriminator -> several AFSK demodulator variants -> HDLC/AX.25
//   -> de-duplication of identical frames.
#pragma once

#include "aprs/afsk_demod.h"
#include "aprs/ax25.h"
#include "dsp/primitives.h"
#include "dsp/spectrum_tap.h"

#include <QHash>
#include <functional>
#include <memory>
#include <vector>

namespace sdrint::aprs {

struct AprsChainConfig {
    double inputRate = 240000;
    double targetHz = 144.39e6;    // monitored frequency
    double offsetHz = 100000;      // hardware center = target + offset
    double channelWidthHz = 12500;
    double deviationHz = 3000;
    bool dcBlock = true;
    double dedupWindowSec = 2.0;
    double audioOnlyRate = 0;      // >0: run the demodulators at this rate (WAV input)
};

struct AprsChainStats {
    quint64 framesDetected = 0;
    quint64 badCrc = 0;
    quint64 validFrames = 0;     // after de-duplication
    quint64 duplicates = 0;
    quint64 samplesIn = 0;
};

class AprsChain {
public:
    using FrameCallback = std::function<void(const Ax25Frame& frame, const QByteArray& raw, int variant)>;

    explicit AprsChain(const AprsChainConfig& cfg = {});
    void configure(const AprsChainConfig& cfg);
    const AprsChainConfig& config() const { return m_cfg; }
    void setFrameCallback(FrameCallback cb) { m_cb = std::move(cb); }

    double hardwareCenterHz() const { return m_cfg.targetHz + m_cfg.offsetHz; }
    double audioRate() const { return m_audioRate; }

    // Raw RTL-SDR samples (interleaved unsigned 8-bit I/Q).
    void processU8(const uint8_t* iq, size_t bytes);
    // Complex baseband samples at inputRate (already centred at hardware center).
    void processComplex(const dsp::cf* x, size_t n);
    // Demodulated FM audio at audioRate (WAV input); bypasses the RF stages.
    void processAudio(const float* audio, size_t n);

    dsp::SpectrumTap& spectrumTap() { return m_tap; }
    AprsChainStats stats() const;
    // Mean input power in dBFS since the last call (0 dBFS = full scale).
    double takeSignalLevelDbfs();
    int variantCount() const { return int(m_demods.size()); }

private:
    void onFrame(const QByteArray& frame, int variant);
    void processBlock(const dsp::cf* x, size_t n);

    AprsChainConfig m_cfg;
    double m_audioRate = 48000;
    dsp::U8ToComplex m_u8;
    dsp::DcBlocker m_dc;
    dsp::Nco m_nco;
    dsp::FirDecimator m_chan;
    dsp::FmDiscriminator m_disc;
    std::vector<std::unique_ptr<AfskDemodulator>> m_demods;
    dsp::SpectrumTap m_tap;

    std::vector<dsp::cf> m_buf, m_shifted, m_dec;
    std::vector<float> m_audio;

    QHash<QByteArray, quint64> m_recent;   // frame -> sample index when seen
    quint64 m_audioSamples = 0;
    quint64 m_duplicates = 0;
    quint64 m_valid = 0;
    quint64 m_samplesIn = 0;
    double m_powerAcc = 0;
    quint64 m_powerCount = 0;
    FrameCallback m_cb;
};

} // namespace sdrint::aprs
