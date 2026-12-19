// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Our own decoders for pagers (POCSAG, FLEX), EAS alerts (SAME), DTMF, the
// German FMS status telegrams and 9600 baud packet radio (G3RUH). Written from
// the protocol descriptions (ITU-R M.584, 47 CFR 11.31, ITU-T Q.23, ...).
#pragma once

#include "decode/native_decoders.h"

#include <QHash>
#include <array>
#include <vector>

namespace sdrint::decode {

// BCH(31,21) with even parity, used by POCSAG and FLEX. First bit sent = bit 31.
uint32_t bchEncode(uint32_t info21);
int bchCorrect(uint32_t& word);   // bits corrected (0...2), or -1

// Two-level FSK without a fixed center: integrates over a symbol and slices
// halfway between the levels lately seen, so a frequency error does not matter.
class BasebandFsk {
public:
    void configure(double rate, double baud, std::function<void(int)> cb);   // 1: the higher frequency
    void process(const float* x, size_t n);

private:
    std::function<void(int)> m_cb;
    std::vector<float> m_ring;
    size_t m_rp = 0;
    double m_sum = 0;
    double m_step = 0, m_clock = 0;   // in symbols; the level is read at 1, changes belong at 0.5
    float m_prev = 0;
    float m_hi = 0, m_lo = 0, m_decay = 0;
};

// ---- POCSAG at one speed. Input: FM discriminator output.
class Pocsag {
public:
    void configure(double rate, int baud, Report r);
    void process(const float* x, size_t n) { m_fsk.process(x, n); }

private:
    void bit(int high);
    void batch();
    void finish();
    Report m_report;
    QString m_name;
    BasebandFsk m_fsk;
    uint32_t m_reg = 0;
    uint32_t m_flip = 0;
    int m_left = 0;              // bits of the batch still to come
    int m_wait = 0;              // bits until the next batch's sync word is due
    std::array<uint32_t, 16> m_words{};
    qint64 m_address = -1;
    int m_function = 0;
    std::vector<int8_t> m_bits;  // of the message; -1: lost
};

// ---- FLEX, 1600...6400 bit/s. Input: FM discriminator output, 1.0 = 6 kHz.
class Flex {
public:
    void configure(double rate, Report r);
    void process(const float* x, size_t n);
    static bool checksum(uint32_t info21);   // of frame, block and vector words

private:
    void syncBit(int high);
    void lock(int mode, bool flip);
    void symbol(float v);
    void frame();
    void phase(int p);
    void page(int p, quint64 capcode, const QString& kind, const QString& text);
    Report m_report;
    double m_rate = 64000;
    BasebandFsk m_fsk;
    uint64_t m_regHi = 0, m_regLo = 0;
    std::vector<float> m_hist;   // ring of samples
    quint64 m_n = 0;
    bool m_locked = false;
    int m_mode = 0;
    float m_center = 0, m_gain = 1;   // scaled, the outer levels are +-1
    double m_next = 0, m_sps = 40;    // end of the symbol being received
    float m_prevSym = 0;
    int m_count = 0;
    uint32_t m_fiw = 0;
    int m_cycle = 0, m_frame = 0;
    std::array<std::array<uint32_t, 88>, 4> m_words{};
    struct Part { QString text; int at = 0; };
    QHash<quint64, Part> m_parts;     // messages sent in several pieces
};

// ---- EAS alerts (SAME headers). Input: FM audio.
class Eas {
public:
    void configure(double rate, Report r);
    void process(const float* x, size_t n);

private:
    void bit(int b);
    void copy();
    void flush();
    Report m_report;
    ToneFsk m_fsk;
    double m_rate = 22050;
    uint64_t m_reg = 0;
    int m_nbits = -1;            // bits of the current character; -1: searching
    uint8_t m_cur = 0;
    QByteArray m_buf;
    QList<QByteArray> m_copies;  // each header is sent three times
    quint64 m_n = 0, m_copyAt = 0, m_endAt = 0;
    bool m_told = false;
};

// ---- DTMF digits, reported as one number. Input: FM audio.
class Dtmf {
public:
    void configure(double rate, Report r);
    void process(const float* x, size_t n);

private:
    void window();
    Report m_report;
    double m_rate = 22050;
    float m_x1 = 0, m_y1 = 0, m_x2 = 0, m_y2 = 0, m_a = 0;
    std::vector<float> m_win;
    size_t m_len = 0;
    char m_last = 0;
    int m_run = 0, m_gap = 0;
    bool m_taken = false;
    QString m_digits;
};

// ---- FMS (German emergency services): 1200 baud status telegrams. Input: FM audio.
class Fms {
public:
    void configure(double rate, Report r);
    void process(const float* x, size_t n) { m_fsk.process(x, n); }
    static int crc(uint64_t bits40);   // 7 bits

private:
    void bit(int high);
    Report m_report;
    ToneFsk m_fsk;
    uint64_t m_reg = 0;
    int m_left = 0;
};

// ---- 9600 baud packet radio (G3RUH). Input: FM discriminator output.
class Packet9600 {
public:
    void configure(double rate, std::function<void(const QByteArray&)> frame);
    void process(const float* x, size_t n) { m_fsk.process(x, n); }

private:
    BasebandFsk m_fsk;
    aprs::HdlcDecoder m_hdlc;
    uint32_t m_reg = 0;
};

} // namespace sdrint::decode
