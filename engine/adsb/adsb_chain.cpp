// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "adsb/adsb_chain.h"

#include <QDateTime>
#include <cmath>
#include <cstring>

namespace sdrint::adsb {

namespace {
constexpr int kPreambleSamples = 16;
constexpr int kFullFrameSamples = kPreambleSamples + 2 * kLongBits;   // 240
constexpr size_t kMaxBlock = 1 << 18;                                 // samples per pass
} // namespace

AdsbChain::AdsbChain(const AdsbChainConfig& cfg)
{
    m_magLut.resize(65536);
    m_powLut.resize(65536);
    for (int q = 0; q < 256; ++q) {
        for (int i = 0; i < 256; ++i) {
            const double fi = (i - 127.5) / 127.5, fq = (q - 127.5) / 127.5;
            const double m = std::sqrt(fi * fi + fq * fq);
            m_magLut[size_t(i | (q << 8))] = uint16_t(std::min(65535.0, std::lround(m * 46340.0) * 1.0));
            m_powLut[size_t(i | (q << 8))] = float(fi * fi + fq * fq);
        }
    }
    configure(cfg);
    m_startMs = QDateTime::currentMSecsSinceEpoch();
}

void AdsbChain::configure(const AdsbChainConfig& cfg)
{
    m_cfg = cfg;
    m_decoder.enableBitFix = cfg.bitFix;
    m_mag.assign(kMaxBlock + kFullFrameSamples, 0);
    m_overlap = 0;
    m_tap.setSource(QStringLiteral("adsb"));
    m_tap.setSampleRate(cfg.sampleRate);
    m_tap.setCenter(cfg.centerHz, 0, false);
    m_tap.setFftSize(2048);
}

qint64 AdsbChain::nowMs() const
{
    return m_startMs + qint64(double(m_samplesIn - m_startSamples) * 1000.0 / m_cfg.sampleRate);
}

void AdsbChain::processU8(const uint8_t* iq, size_t bytes)
{
    size_t pairs = bytes / 2;
    while (pairs > 0) {
        const size_t n = std::min(pairs, kMaxBlock);
        m_tap.pushU8(iq, n);
        uint16_t* dst = m_mag.data() + m_overlap;
        double p = 0;
        for (size_t k = 0; k < n; ++k) {
            const size_t idx = size_t(iq[2 * k]) | (size_t(iq[2 * k + 1]) << 8);
            dst[k] = m_magLut[idx];
            if ((k & 3) == 0)
                p += m_powLut[idx];
        }
        m_powerAcc += p;
        m_powerCount += (n + 3) / 4;
        m_samplesIn += n;
        demodulate(m_overlap + int(n));
        iq += 2 * n;
        pairs -= n;
    }
    const qint64 now = nowMs();
    if (now - m_lastExpireMs > 1000) {
        m_lastExpireMs = now;
        m_tracker.expire(now);
        m_decoder.filter().expire(now);
    }
}

void AdsbChain::demodulate(int count)
{
    const uint16_t* mag = m_mag.data();
    const int last = count - kFullFrameSamples;
    uint8_t msg[14];
    int j = 0;
    // noise floor estimate: mean magnitude of this block (frames are sparse)
    uint64_t sum = 0;
    for (int k = 0; k < count; k += 8)
        sum += mag[k];
    const int floor = std::max<int>(16, int(sum / uint64_t(std::max(1, count / 8))));
    const int minPulse = floor * 2;   // pulses must be ~6 dB above the floor

    for (; j < last; ++j) {
        const uint16_t* m = mag + j;
        // cheap shape test first: rising edges of the four preamble pulses
        if (!(m[0] > m[1] && m[2] > m[1] && m[2] > m[3] && m[7] > m[6] && m[7] > m[8] && m[9] > m[8]))
            continue;
        const int pulse = int(m[0]) + m[2] + m[7] + m[9];
        if (pulse < 4 * minPulse)
            continue;
        // correlation against the gaps and the quiet zone after the preamble
        const int quiet = int(m[1]) + m[3] + m[4] + m[5] + m[6] + m[8] + m[11] + m[12] + m[13] + m[14];
        // mean pulse level must exceed the mean quiet level by ~2x (6 dB)
        if (pulse * 10 < quiet * 4 * 2)
            continue;
        const int high = pulse / 6;
        if (m[4] >= high * 2 || m[5] >= high * 2)
            continue;

        // slice the first byte to learn the frame length
        std::memset(msg, 0, sizeof msg);
        const uint16_t* d = m + kPreambleSamples;
        for (int i = 0; i < 8; ++i)
            if (d[2 * i] > d[2 * i + 1])
                msg[0] |= uint8_t(0x80 >> i);
        const int df = msg[0] >> 3;
        if (!(df == 0 || df == 4 || df == 5 || df == 11 || df == 16 || df == 17 || df == 18 || df == 19 || df == 20 || df == 21))
            continue;
        ++m_preambles;
        const int nbits = frameBits(df);
        int weak = 0;
        for (int i = 8; i < nbits; ++i) {
            const int a = d[2 * i], b = d[2 * i + 1];
            if (a > b)
                msg[i / 8] |= uint8_t(0x80 >> (i % 8));
            else if (a == b)
                ++weak;
        }
        if (weak > 8)
            continue;
        const qint64 now = nowMs() - qint64(double(count - j) * 1000.0 / m_cfg.sampleRate);
        auto decoded = m_decoder.decode(msg, now);
        if (!decoded)
            continue;
        if (m_msgCb)
            m_msgCb(*decoded);
        for (const Event& e : m_tracker.update(*decoded, now))
            if (m_eventCb)
                m_eventCb(e);
        j += kPreambleSamples + 2 * nbits - 1;   // skip the frame
    }
    // keep the tail so frames across block boundaries are found
    const int keepFrom = std::max(j, count - kFullFrameSamples);
    const int keep = count - keepFrom;
    if (keep > 0)
        std::memmove(m_mag.data(), m_mag.data() + keepFrom, size_t(keep) * sizeof(uint16_t));
    m_overlap = std::max(0, keep);
}

AdsbChainStats AdsbChain::stats() const
{
    AdsbChainStats s;
    auto& d = const_cast<Decoder&>(m_decoder).stats();
    s.preambles = m_preambles;
    s.badCrc = d.badCrc;
    s.validFrames = d.valid;
    s.corrected = d.corrected;
    s.samplesIn = m_samplesIn;
    s.aircraft = m_tracker.activeCount();
    return s;
}

double AdsbChain::takeSignalLevelDbfs()
{
    if (m_powerCount == 0)
        return -120.0;
    const double mean = m_powerAcc / double(m_powerCount);
    m_powerAcc = 0;
    m_powerCount = 0;
    return 10.0 * std::log10(mean + 1e-12);
}

} // namespace sdrint::adsb
