// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// LoRa receiver: channel filter (kept oversampled for sub-chip timing),
// preamble detection by dechirping, time and frequency offset estimation from
// the preamble upchirps and the SFD downchirps, sync word check, sampling
// clock drift compensation and symbol demodulation.
#pragma once

#include "dsp/fft.h"
#include "dsp/primitives.h"
#include "dsp/spectrum_tap.h"
#include "lora/lora_codec.h"

#include <functional>
#include <memory>
#include <vector>

namespace sdrint::lora {

struct LoraRxConfig {
    double inputRate = 1000000;   // complex samples per second at the input
    double bandwidth = 250000;    // LoRa bandwidth (= chip rate); inputRate should be a multiple
    int sf = 11;
    double offsetHz = 0;          // hardware centre minus the monitored frequency
    double carrierHz = 906.875e6; // monitored frequency (for clock drift estimation)
    int syncWord = 0x2B;          // Meshtastic; < 0 disables the check
    int minPreamble = 5;          // upchirps needed to declare a preamble
};

struct LoraPacket {
    LoraFrame frame;
    double cfoHz = 0;
    double rssiDb = -120;   // signal power, dB relative to full scale
    double snrDb = 0;
    double noiseDb = -120;
    quint64 sampleIndex = 0;   // start of the data symbols, in input samples
    int syncWord = -1;         // as received (Meshtastic 0x2B, LoRaWAN 0x34, MeshCore and private 0x12)
};

struct LoraRxStats {
    quint64 preambles = 0;
    quint64 badHeaders = 0;
    quint64 badCrc = 0;
    quint64 packets = 0;       // decoded with a valid CRC
    quint64 samplesIn = 0;
};

class LoraReceiver {
public:
    using PacketCallback = std::function<void(const LoraPacket&)>;

    explicit LoraReceiver(const LoraRxConfig& cfg = {});
    void configure(const LoraRxConfig& cfg);
    void setCallback(PacketCallback cb) { m_cb = std::move(cb); }
    const LoraRxConfig& config() const { return m_cfg; }

    void processU8(const uint8_t* iq, size_t bytes);
    void processComplex(const dsp::cf* x, size_t n);

    dsp::SpectrumTap& spectrumTap() { return m_tap; }
    LoraRxStats stats() const { return m_stats; }
    const std::vector<int>& lastRawSymbols() const { return m_raw; }   // diagnostics
    double lastCfoBins() const { return m_cfoBins; }
    double takeSignalLevelDbfs();

private:
    struct Peak {
        int bin = 0;
        double fracBin = 0;   // bin with sub-bin interpolation
        float mag = 0;        // |X|^2 at the peak
        float ratio = 0;      // peak / mean of the other bins
        dsp::cf value;        // X[0]
    };
    void processBlock(const dsp::cf* x, size_t n);
    void run();
    // Dechirps the symbol starting at fine sample position pos (input-rate
    // samples; fractional), with a frequency correction in FFT bins.
    Peak dechirp(double pos, bool down, double cfoBins = 0);
    bool synchronize(double sfdWindow, double fUp, double fDown);
    void startDecode();
    void tryDecode();
    void trim();
    qint64 end() const { return m_base + qint64(m_buf.size()); }
    bool available(double pos) const;

    LoraRxConfig m_cfg;
    int m_n = 2048;
    int m_os = 4;          // input samples per chip
    double m_symFine = 0;  // nominal symbol length in input samples
    LoraParams m_params;
    dsp::U8ToComplex m_u8;
    dsp::Nco m_nco;
    dsp::FirDecimator m_fir;
    std::vector<dsp::cf> m_in, m_shifted, m_filtered;
    std::unique_ptr<dsp::Fft> m_fft;
    std::vector<dsp::cf> m_up, m_work;
    std::vector<float> m_mag;
    dsp::SpectrumTap m_tap;

    // filtered sample history at the input rate
    std::vector<dsp::cf> m_buf;
    qint64 m_base = 0;   // absolute index of m_buf[0]
    qint64 m_pos = 0;    // next search window

    enum class State { Search, SeekSfd, Decode } m_state = State::Search;
    int m_run = 0;
    int m_lastBin = -1;
    int m_seek = 0;
    int m_kUp = 0;
    double m_fUp = 0;

    // packet being decoded (positions in input samples)
    double m_dataStart = 0;
    double m_cfoBins = 0;
    int m_syncSeen = -1;
    double m_symLen = 0;
    std::vector<int> m_raw;
    int m_needSymbols = 0;
    double m_sigAcc = 0, m_noiseAcc = 0;
    int m_sigCount = 0;

    double m_powerAcc = 0;
    quint64 m_powerCount = 0;
    LoraRxStats m_stats;
    PacketCallback m_cb;
};

} // namespace sdrint::lora
