// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "aprs/aprs_chain.h"

#include <cmath>

namespace sdrint::aprs {

namespace {
constexpr size_t kBlock = 16384;
}

AprsChain::AprsChain(const AprsChainConfig& cfg) { configure(cfg); }

void AprsChain::configure(const AprsChainConfig& cfg)
{
    m_cfg = cfg;
    const int decim = std::max(1, int(std::lround(cfg.inputRate / 48000.0)));
    m_audioRate = cfg.audioOnlyRate > 0 ? cfg.audioOnlyRate : cfg.inputRate / decim;
    m_nco.setFrequency(cfg.offsetHz, cfg.inputRate);
    m_nco.reset();
    m_dc.reset();
    // channel filter: half the channel width as cutoff, ~1.6 audio-rate taps per output
    int taps = int(std::lround(cfg.inputRate / 1850.0)) | 1;
    taps = std::max(31, std::min(255, taps));
    m_chan.configure(dsp::designLowpass(taps, cfg.channelWidthHz / 2.0, cfg.inputRate), decim);
    m_disc.configure(m_audioRate, cfg.deviationHz);

    // Demodulator variants with different filter settings; identical frames
    // decoded by several of them are reported once.
    m_demods.clear();
    AfskConfig a;
    a.sampleRate = m_audioRate;
    a.prefilter = false;
    a.spaceGain = 1.0f;
    m_demods.push_back(std::make_unique<AfskDemodulator>(a));
    AfskConfig b = a;
    b.prefilter = true;
    b.spaceGain = 1.0f;
    m_demods.push_back(std::make_unique<AfskDemodulator>(b));
    AfskConfig c = a;
    c.prefilter = true;
    c.spaceGain = 1.6f;          // de-emphasised audio: boost space
    m_demods.push_back(std::make_unique<AfskDemodulator>(c));
    for (size_t i = 0; i < m_demods.size(); ++i) {
        const int variant = int(i);
        m_demods[i]->hdlc().setCallback([this, variant](const QByteArray& f) { onFrame(f, variant); });
    }

    m_buf.assign(kBlock, dsp::cf());
    m_shifted.assign(kBlock, dsp::cf());
    m_dec.assign(kBlock / size_t(decim) + 2, dsp::cf());
    m_audio.assign(kBlock / size_t(decim) + 2, 0.f);

    m_tap.setSource(QStringLiteral("aprs"));
    m_tap.setSampleRate(cfg.inputRate);
    // the band as the dongle receives it, with its DC spike in the middle and
    // the monitored frequency at -offset
    m_tap.setCenter(cfg.targetHz + cfg.offsetHz, 0, true);
    m_recent.clear();
}

void AprsChain::processU8(const uint8_t* iq, size_t bytes)
{
    size_t pairs = bytes / 2;
    while (pairs > 0) {
        const size_t n = std::min(pairs, kBlock);
        m_u8.convert(iq, n, m_buf.data());
        processBlock(m_buf.data(), n);
        iq += 2 * n;
        pairs -= n;
    }
}

void AprsChain::processComplex(const dsp::cf* x, size_t total)
{
    while (total > 0) {
        const size_t n = std::min(total, kBlock);
        std::copy(x, x + n, m_buf.begin());
        processBlock(m_buf.data(), n);
        x += n;
        total -= n;
    }
}

void AprsChain::processBlock(const dsp::cf* in, size_t n)
{
    m_samplesIn += n;
    double p = 0;
    for (size_t i = 0; i < n; ++i)
        p += double(std::norm(in[i]));
    m_powerAcc += p;
    m_powerCount += n;

    dsp::cf* x = const_cast<dsp::cf*>(in);   // in == m_buf, owned by us
    if (m_cfg.dcBlock)
        m_dc.process(x, n);
    m_tap.push(x, n);   // before the shift, which wraps the band's edge around
    m_nco.mix(x, m_shifted.data(), n);
    const size_t m = m_chan.process(m_shifted.data(), n, m_dec.data());
    m_disc.process(m_dec.data(), m, m_audio.data());
    processAudio(m_audio.data(), m);
}

void AprsChain::processAudio(const float* audio, size_t n)
{
    for (auto& d : m_demods)
        d->process(audio, n);
    m_audioSamples += n;
}

void AprsChain::onFrame(const QByteArray& frame, int variant)
{
    const quint64 window = quint64(m_cfg.dedupWindowSec * m_audioRate);
    // prune old entries
    if (m_recent.size() > 64) {
        for (auto it = m_recent.begin(); it != m_recent.end();) {
            if (m_audioSamples - it.value() > window)
                it = m_recent.erase(it);
            else
                ++it;
        }
    }
    auto it = m_recent.find(frame);
    if (it != m_recent.end() && m_audioSamples - it.value() <= window) {
        ++m_duplicates;
        return;
    }
    m_recent.insert(frame, m_audioSamples);
    auto parsed = parseAx25(frame);
    if (!parsed)
        return;
    ++m_valid;
    if (m_cb)
        m_cb(*parsed, frame, variant);
}

AprsChainStats AprsChain::stats() const
{
    AprsChainStats s;
    // a frame seen by several variants counts once; report the best variant's counters
    for (const auto& d : m_demods) {
        s.framesDetected = std::max<quint64>(s.framesDetected, d->hdlc().framesDetected);
        s.badCrc = std::max<quint64>(s.badCrc, d->hdlc().badCrc);
    }
    s.validFrames = m_valid;
    s.duplicates = m_duplicates;
    s.samplesIn = m_samplesIn;
    return s;
}

double AprsChain::takeSignalLevelDbfs()
{
    if (m_powerCount == 0)
        return -120.0;
    const double mean = m_powerAcc / double(m_powerCount);
    m_powerAcc = 0;
    m_powerCount = 0;
    return 10.0 * std::log10(mean + 1e-12);
}

} // namespace sdrint::aprs
