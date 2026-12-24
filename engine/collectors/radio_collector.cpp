// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "collectors/radio_collector.h"

#include <cmath>

namespace sdrint {

RadioCollector::RadioCollector(QString source, QString name, QObject* parent)
    : Collector(parent), m_source(std::move(source)), m_name(std::move(name))
{
    m_tap.setSource(m_source);
}

void RadioCollector::setFrequencies(const QList<double>& hz)
{
    QMutexLocker l(&m_freqMutex);
    m_wanted = hz;
}

QList<double> RadioCollector::frequencies() const
{
    QMutexLocker l(&m_freqMutex);
    return m_wanted;
}

device::TuneConfig RadioCollector::tuneConfig() const
{
    device::TuneConfig c;
    c.sampleRate = uint32_t(std::llround(streamRate()));
    c.centerHz = uint32_t(std::llround(centerHz()));
    c.gainTenthsDb = m_gain;
    c.ppm = m_ppm;
    return c;
}

double RadioCollector::displayCenterHz() const
{
    return centerHz();
}

void RadioCollector::setSpectrumOptions(int fftSize, int rowsPerSecond)
{
    m_tap.setFftSize(fftSize);
    m_tap.setRowsPerSecond(rowsPerSecond);
}

void RadioCollector::onStreamStart(const device::TuneConfig& cfg)
{
    m_freqs = frequencies();
    m_rateNow = cfg.sampleRate;
    m_tap.setSampleRate(cfg.sampleRate);
    m_tap.setCenter(cfg.centerHz, 0, false);
    m_tap.setSink([this](dsp::SpectrumRow&& r) { publishRow(std::move(r)); });
    m_rate.store(cfg.sampleRate);
    m_offline = false;
    m_samples = 0;
    m_powerAcc = 0;
    m_powerCount = 0;
    configureChain(cfg.sampleRate, cfg.centerHz);
    m_statsTimer.start();
}

void RadioCollector::onSamples(const uint8_t* iq, size_t bytes)
{
    const size_t n = bytes / 2;
    m_buf.resize(n);
    m_u8.convert(iq, n, m_buf.data());
    process(m_buf.data(), n);
}

void RadioCollector::startOffline(double rate, double centerHz, qint64 startMs)
{
    device::TuneConfig cfg = tuneConfig();
    cfg.sampleRate = uint32_t(std::llround(rate));
    cfg.centerHz = uint32_t(std::llround(centerHz));
    onStreamStart(cfg);
    m_offline = true;
    m_startMs = startMs;
}

void RadioCollector::processComplex(const dsp::cf* x, size_t n)
{
    process(x, n);
}

void RadioCollector::process(const dsp::cf* x, size_t n)
{
    double p = 0;
    for (size_t i = 0; i < n; i += 16)
        p += std::norm(x[i]);
    m_powerAcc += p;
    m_powerCount += (n + 15) / 16;
    m_tap.push(x, n);
    processBlock(x, n);
    m_samples += n;
    if (!m_statsTimer.isValid() || m_statsTimer.elapsed() >= 1000) {
        if (m_powerCount)
            m_level.store(10.0 * std::log10(m_powerAcc / double(m_powerCount) + 1e-12));
        m_powerAcc = 0;
        m_powerCount = 0;
        m_statsTimer.restart();
    }
}

qint64 RadioCollector::sampleTimeMs() const
{
    if (m_offline && m_rateNow > 0)
        return m_startMs + qint64(double(m_samples) * 1000.0 / m_rateNow);
    return nowUtcMs();
}

void RadioCollector::emitEvent(const Event& e, bool count)
{
    if (count)
        m_valid.fetch_add(1);
    noteEvent(e);
}

} // namespace sdrint
