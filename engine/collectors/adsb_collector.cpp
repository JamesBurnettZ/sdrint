// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "collectors/adsb_collector.h"

namespace sdrint {

AdsbCollector::AdsbCollector(QObject* parent) : Collector(parent)
{
    m_chain.setEventCallback([this](const Event& e) { noteEvent(e); });
}

device::TuneConfig AdsbCollector::tuneConfig() const
{
    device::TuneConfig c;
    c.sampleRate = 2000000;
    c.centerHz = 1090000000;
    c.gainTenthsDb = m_gain;
    c.ppm = m_ppm;
    return c;
}

void AdsbCollector::setSpectrumOptions(int fftSize, int rowsPerSecond)
{
    m_fftSize.store(fftSize);
    m_rows.store(rowsPerSecond);
    m_chain.spectrumTap().setFftSize(fftSize);
    m_chain.spectrumTap().setRowsPerSecond(rowsPerSecond);
}

void AdsbCollector::onStreamStart(const device::TuneConfig& cfg)
{
    adsb::AdsbChainConfig c;
    c.sampleRate = cfg.sampleRate;
    c.centerHz = cfg.centerHz;
    m_chain.configure(c);
    m_chain.setHome(m_homeLat, m_homeLon);
    m_chain.setStartTime(nowUtcMs());
    m_chain.tracker().clear();
    m_chain.spectrumTap().setFftSize(m_fftSize.load());
    m_chain.spectrumTap().setRowsPerSecond(m_rows.load());
    m_chain.spectrumTap().setSink([this](dsp::SpectrumRow&& r) { publishRow(std::move(r)); });
    m_rate.store(cfg.sampleRate);
    m_statsTimer.start();
}

void AdsbCollector::onSamples(const uint8_t* iq, size_t bytes)
{
    m_chain.processU8(iq, bytes);
    updateStats();
}

void AdsbCollector::startOffline(qint64 startMs)
{
    onStreamStart(tuneConfig());
    m_chain.setStartTime(startMs);
}

void AdsbCollector::updateStats()
{
    const adsb::AdsbChainStats s = m_chain.stats();
    m_detected.store(s.preambles);
    m_badCrc.store(s.badCrc);
    m_valid.store(s.validFrames);
    if (!m_statsTimer.isValid() || m_statsTimer.elapsed() >= 1000) {
        m_level.store(m_chain.takeSignalLevelDbfs());
        m_statsTimer.restart();
    }
}

} // namespace sdrint
