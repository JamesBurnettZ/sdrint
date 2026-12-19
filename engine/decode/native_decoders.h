// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Decoders that need no outside program: AIS (ships), ACARS (airliners), RDS
// (FM broadcast), MDC-1200 (two-way radio IDs), CTCSS and DCS (squelch codes),
// and a baud-rate estimate for signals nothing else recognises.
#pragma once

#include "aprs/ax25.h"
#include "dsp/primitives.h"

#include <QByteArray>
#include <QString>
#include <QVector>
#include <array>
#include <functional>
#include <vector>

namespace sdrint::decode {

// (protocol, text)
using Report = std::function<void(const QString&, const QString&)>;

// Arbitrary-ratio resampler (windowed sinc, linear interpolation between phases).
class Resampler {
public:
    void configure(double inRate, double outRate, double cutoffHz);
    void process(const float* in, size_t n, std::vector<float>& out);   // appends to out

private:
    static constexpr int kPhases = 64;
    int m_taps = 0;
    std::vector<float> m_h;      // (kPhases + 1) x m_taps
    std::vector<float> m_hist;   // doubled delay line
    int m_pos = 0;
    double m_step = 1, m_t = 0;
};

// Two-level slicer with clock recovery: calls back with one bit per symbol.
class Slicer {
public:
    void configure(double rate, double baud, std::function<void(int)> cb, float offset = 0);
    void push(float v);

private:
    std::function<void(int)> m_cb;
    float m_offset = 0;
    bool m_prev = false;
    int32_t m_pll = 0, m_step = 0;
};

// Two audio tones around centerHz: the output is positive for the higher one.
class ToneFsk {
public:
    void configure(double rate, double centerHz, double shiftHz, double baud, std::function<void(int)> cb);
    void process(const float* x, size_t n);

private:
    dsp::Nco m_nco;
    dsp::FirDecimator m_lp;
    dsp::FmDiscriminator m_disc;
    Slicer m_slice;
    std::vector<dsp::cf> m_in, m_bb;
    std::vector<float> m_d, m_ring;
    float m_sum = 0;
    size_t m_rp = 0;
};

// ---- AIS: 9600 baud GMSK, HDLC. Input: FM discriminator output in units of 2.4 kHz.
QString describeAis(const QByteArray& payload);   // payload without FCS, bytes as received
class Ais {
public:
    void configure(double rate, Report r);
    void process(const float* x, size_t n);

private:
    static constexpr int kSlicers = 5;   // at different frequency offsets
    Report m_report;
    std::array<aprs::HdlcDecoder, kSlicers> m_hdlc;
    std::array<Slicer, kSlicers> m_slice;
    std::vector<float> m_ring;
    float m_sum = 0;
    size_t m_rp = 0;
    QByteArray m_last;
    quint64 m_n = 0, m_lastAt = 0;
};

// ---- ACARS: 2400 bit/s MSK on an AM carrier. Input: the AM envelope.
class Acars {
public:
    void configure(double rate, Report r);
    void process(const float* x, size_t n) { m_fsk.process(x, n); }

private:
    void bit(int high);
    void finish();
    Report m_report;
    ToneFsk m_fsk;
    uint32_t m_reg = 0;
    int m_level = 0, m_state = 0, m_nbits = 0, m_tail = 0, m_flip = 0;
    uint8_t m_cur = 0;
    QByteArray m_buf;
};

// ---- MDC-1200. Input: FM audio.
class Mdc1200 {
public:
    void configure(double rate, Report r);
    void process(const float* x, size_t n) { m_fsk.process(x, n); }
    static uint16_t crc(const uint8_t* p, int n);

private:
    void bit(int high);
    Report m_report;
    ToneFsk m_fsk;
    uint64_t m_reg = 0;
    int m_level = 0, m_left = 0, m_flip = 0;
    std::array<uint8_t, 112> m_bits{};
};

// ---- M17 text messages and other packets (dsd-fme only does M17 voice).
// Input: FM discriminator output at 48 kHz.
class M17Packet {
public:
    void configure(Report r);
    void process(const float* x, size_t n);

private:
    void frame(bool packet, size_t end, float gain, float offset);
    bool link(const std::vector<uint8_t>& bits);
    Report m_report;
    dsp::FirReal m_rrc;
    std::vector<float> m_buf;        // filtered samples
    struct Hit { size_t at = 0; float score = 0, gain = 1, offset = 0; bool packet = false; };
    Hit m_hit;
    size_t m_pos = 0;
    QByteArray m_data;
    QString m_from, m_to;
    bool m_encrypted = false;
    quint64 m_n = 0, m_linkAt = 0;
    int m_next = -1;                 // the packet frame expected next; -1: no link
};

// ---- CTCSS and DCS. Input: FM discriminator output.
uint32_t dcsWord(int octalCode);   // 23 bits, sent lowest bit first
class Subtone {
public:
    void configure(double rate, Report r);
    void process(const float* x, size_t n);

private:
    void window();
    void bit(int b);
    Report m_report;
    dsp::FirDecimator m_lp;
    std::vector<dsp::cf> m_in, m_out;
    std::vector<float> m_win;
    double m_rate = 1000;
    float m_dc = 0;
    Slicer m_slice;
    uint32_t m_reg = 0;
    quint64 m_bits = 0, m_hitAt = 0;
    int m_hitCode = -1, m_hits = 0;
    int m_lastTone = -1;
};

// ---- RDS. Input: wide FM discriminator output.
class Rds {
public:
    void configure(double rate, Report r);
    void process(const float* x, size_t n);
    void pushBit(int b);   // after differential decoding
    static uint16_t checkword(uint16_t data);

private:
    void group(const uint16_t* b, const bool* ok);
    Report m_report;
    dsp::Nco m_nco;
    dsp::FirDecimator m_lp;
    std::vector<dsp::cf> m_in, m_bb;
    double m_phase = 0, m_freq = 0, m_sps = 13, m_clk = 0;
    float m_mag = 1e-3f;
    std::vector<float> m_w, m_ring;
    size_t m_rp = 0;
    std::array<float, 16> m_energy{};
    int m_lastBin = 0, m_bestBin = 0, m_since = 0, m_prevBit = 0;
    uint32_t m_reg = 0;
    bool m_sync = false;
    int m_count = 0, m_block = 0, m_bad = 0, m_total = 0;
    quint64 m_n = 0, m_matchAt = 0;
    int m_matchBlock = -1;
    uint16_t m_g[4] = {};
    bool m_ok[4] = {};
    int m_pi = -1, m_ab = -1, m_groups = 0;
    QByteArray m_ps, m_psPrev, m_rt;
    uint32_t m_psSeen = 0, m_rtSeen = 0;
    QString m_psSent, m_rtSent, m_infoSent;
};

// Estimated symbol rate of one second of FM discriminator output; 0: none found.
int estimateBaud(const std::vector<float>& x, double rate);

} // namespace sdrint::decode
