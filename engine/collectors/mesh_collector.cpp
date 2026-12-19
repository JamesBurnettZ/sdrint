// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "collectors/mesh_collector.h"

namespace sdrint {

MeshCollector::MeshCollector(QObject* parent) : Collector(parent)
{
    m_rx.setCallback([this](const lora::LoraPacket& p) { onPacket(p); });
}

void MeshCollector::setPreset(const QString& name)
{
    if (const auto p = lora::meshPreset(name))
        m_preset = *p;
}

device::TuneConfig MeshCollector::tuneConfig() const
{
    device::TuneConfig c;
    c.sampleRate = uint32_t(streamRate());
    c.centerHz = uint32_t(std::llround(m_freqHz + kOffsetHz));
    c.gainTenthsDb = m_gain;
    c.ppm = m_ppm;
    return c;
}

void MeshCollector::setSpectrumOptions(int fftSize, int rowsPerSecond)
{
    m_fftSize.store(fftSize);
    m_rows.store(rowsPerSecond);
    m_rx.spectrumTap().setFftSize(fftSize);
    m_rx.spectrumTap().setRowsPerSecond(rowsPerSecond);
}

void MeshCollector::onStreamStart(const device::TuneConfig& cfg)
{
    lora::LoraRxConfig c;
    c.inputRate = cfg.sampleRate;
    c.bandwidth = m_preset.bandwidth;
    c.sf = m_preset.sf;
    c.offsetHz = double(cfg.centerHz) - m_freqHz;
    c.carrierHz = m_freqHz;
    m_rx.configure(c);
    m_streamRate = cfg.sampleRate;
    m_rx.spectrumTap().setFftSize(m_fftSize.load());
    m_rx.spectrumTap().setRowsPerSecond(m_rows.load());
    m_rx.spectrumTap().setSink([this](dsp::SpectrumRow&& r) { publishRow(std::move(r)); });
    m_rate.store(cfg.sampleRate);
    m_startMs = nowUtcMs();
    m_offline = false;
    m_statsTimer.start();
}

void MeshCollector::onSamples(const uint8_t* iq, size_t bytes)
{
    m_rx.processU8(iq, bytes);
    updateStats();
}

void MeshCollector::startOffline(double sampleRate, double offsetHz, qint64 startMs)
{
    device::TuneConfig cfg = tuneConfig();
    cfg.sampleRate = uint32_t(sampleRate);
    cfg.centerHz = uint32_t(std::llround(m_freqHz + offsetHz));
    onStreamStart(cfg);
    m_startMs = startMs;
    m_offline = true;
}

void MeshCollector::processComplex(const dsp::cf* x, size_t n)
{
    m_rx.processComplex(x, n);
    updateStats();
}

void MeshCollector::onPacket(const lora::LoraPacket& p)
{
    const auto h = lora::parseMeshHeader(p.frame.payload);
    if (!h) {
        ++m_noHeader;   // a LoRa frame with the Meshtastic sync word but no valid header
        return;
    }
    lora::MeshRadioInfo r;
    r.freqMhz = m_freqHz / 1e6;
    r.preset = m_preset.name;
    r.rssiDb = p.rssiDb;
    r.snrDb = p.snrDb;
    r.cfoHz = p.cfoHz;
    r.codingRate = p.frame.header.cr;
    r.correctedCodewords = p.frame.correctedCodewords;
    // offline: time from the sample position; live: the wall clock
    const qint64 ts = m_offline ? m_startMs + qint64(double(p.sampleIndex) / m_streamRate * 1000.0) : nowUtcMs();
    Event e = lora::meshEvent(*h, r, ts);
    QList<lora::MeshChannelKey> channels;
    {
        QMutexLocker l(&m_channelMutex);
        channels = m_channels;
    }
    if (lora::meshDecodeInto(e, *h, p.frame.payload.mid(16), channels, &m_names) != 0)
        ++m_decoded;
    else if (m_names.contains(h->from))
        e.name = m_names.value(h->from);   // known from an earlier node info packet
    noteEvent(e);
}

void MeshCollector::setChannels(const QList<lora::MeshChannelKey>& channels)
{
    QMutexLocker l(&m_channelMutex);
    m_channels = channels;
}

void MeshCollector::updateStats()
{
    const lora::LoraRxStats s = m_rx.stats();
    m_detected.store(s.preambles);
    m_badCrc.store(s.badCrc + s.badHeaders);
    m_valid.store(s.packets - std::min<quint64>(s.packets, m_noHeader));
    if (!m_statsTimer.isValid() || m_statsTimer.elapsed() >= 1000) {
        m_level.store(m_rx.takeSignalLevelDbfs());
        m_statsTimer.restart();
    }
}

} // namespace sdrint
