// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "collectors/aprs_collector.h"

#include "aprs/aprs_parser.h"

namespace sdrint {

AprsCollector::AprsCollector(QString source, QString name, double freqHz, QObject* parent)
    : AprsCollector(parent)
{
    m_source = std::move(source);
    m_name = std::move(name);
    m_freqHz = freqHz;
}

AprsCollector::AprsCollector(QObject* parent) : Collector(parent)
{
    m_chain.setFrameCallback([this](const aprs::Ax25Frame& f, const QByteArray&, int) { handleFrame(f); });
}

device::TuneConfig AprsCollector::tuneConfig() const
{
    device::TuneConfig c;
    c.sampleRate = 240000;
    c.centerHz = uint32_t(std::llround(m_freqHz + m_offsetHz));
    c.gainTenthsDb = m_gain;
    c.ppm = m_ppm;
    return c;
}

void AprsCollector::setSpectrumOptions(int fftSize, int rowsPerSecond)
{
    m_fftSize.store(fftSize);
    m_rows.store(rowsPerSecond);
    m_chain.spectrumTap().setFftSize(fftSize);
    m_chain.spectrumTap().setRowsPerSecond(rowsPerSecond);
}

void AprsCollector::onStreamStart(const device::TuneConfig& cfg)
{
    aprs::AprsChainConfig c;
    c.inputRate = cfg.sampleRate;
    c.targetHz = m_freqHz;
    c.offsetHz = double(cfg.centerHz) - m_freqHz;
    m_chain.configure(c);
    m_chain.spectrumTap().setSource(m_source);
    m_chain.spectrumTap().setFftSize(m_fftSize.load());
    m_chain.spectrumTap().setRowsPerSecond(m_rows.load());
    m_chain.spectrumTap().setSink([this](dsp::SpectrumRow&& r) { publishRow(std::move(r)); });
    m_rate.store(cfg.sampleRate);
    m_offlineRate = 0;
    m_statsTimer.start();
}

void AprsCollector::onSamples(const uint8_t* iq, size_t bytes)
{
    m_chain.processU8(iq, bytes);
    m_offlineSamples += bytes / 2;
    updateStats();
}

void AprsCollector::startOffline(double inputRate)
{
    device::TuneConfig cfg = tuneConfig();
    cfg.sampleRate = uint32_t(inputRate);
    onStreamStart(cfg);
    m_offlineSamples = 0;
}

void AprsCollector::processComplexOffline(const dsp::cf* x, size_t n)
{
    m_chain.processComplex(x, n);
    m_offlineSamples += n;
    updateStats();
}

void AprsCollector::startAudio(double audioRate)
{
    // configure the chain so its demodulators run at the WAV sample rate
    aprs::AprsChainConfig c;
    c.inputRate = audioRate;
    c.audioOnlyRate = audioRate;
    c.targetHz = m_freqHz;
    c.offsetHz = 0;
    m_chain.configure(c);
    m_rate.store(audioRate);
    m_offlineSamples = 0;
    m_statsTimer.start();
}

void AprsCollector::processAudio(const float* audio, size_t n)
{
    m_chain.processAudio(audio, n);
    m_offlineSamples += n;
    updateStats();
}

qint64 AprsCollector::eventTime() const
{
    if (m_offlineRate > 0)
        return m_offlineStart + qint64(double(m_offlineSamples) * 1000.0 / m_offlineRate);
    return nowUtcMs();
}

void AprsCollector::handleFrame(const aprs::Ax25Frame& f)
{
    const aprs::Packet p = aprs::parse(f.source(), f.destination(), f.path(), f.info);
    Event e = aprs::toEvent(p, eventTime(), m_freqHz / 1e6);
    e.source = m_source;
    updateStats(true);
    noteEvent(e);
}

void AprsCollector::updateStats(bool force)
{
    const aprs::AprsChainStats s = m_chain.stats();
    m_detected.store(s.framesDetected);
    m_badCrc.store(s.badCrc);
    m_valid.store(s.validFrames);
    if (force || !m_statsTimer.isValid() || m_statsTimer.elapsed() >= 1000) {
        if (!force) {
            m_level.store(m_chain.takeSignalLevelDbfs());
            m_statsTimer.restart();
        }
    }
}

} // namespace sdrint
