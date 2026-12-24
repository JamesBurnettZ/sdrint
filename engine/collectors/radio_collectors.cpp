// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "collectors/radio_collectors.h"

#include "decode/meaning.h"

#include <QJsonObject>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>

namespace sdrint {

namespace {

// true when key was seen within windowMs (and remembers it now)
bool seenRecently(QHash<QString, qint64>& recent, const QString& key, qint64 nowMs, qint64 windowMs)
{
    if (recent.size() > 5000) {
        for (auto it = recent.begin(); it != recent.end();)
            it = nowMs - it.value() > windowMs ? recent.erase(it) : std::next(it);
    }
    const auto it = recent.constFind(key);
    const bool seen = it != recent.cend() && nowMs - it.value() < windowMs;
    if (!seen)
        recent.insert(key, nowMs);
    return seen;
}

} // namespace

// --------------------------------------------------------------- MeshCore

MeshcoreCollector::MeshcoreCollector(QObject* parent) : RadioCollector(kSourceMeshcore, QStringLiteral("MeshCore"), parent)
{
    m_rx.setCallback([this](const lora::LoraPacket& p) { onPacket(p); });
}

void MeshcoreCollector::setModem(int sf, double bandwidthHz)
{
    m_sf.store(sf);
    m_bw.store(bandwidthHz);
}

double MeshcoreCollector::centerHz() const
{
    const QList<double> f = frequencies();
    return (f.isEmpty() ? 910.525e6 : f.first()) + kOffsetHz;
}

void MeshcoreCollector::configureChain(double rate, double center)
{
    m_freqHz = m_freqs.isEmpty() ? 910.525e6 : m_freqs.first();
    lora::LoraRxConfig c;
    c.inputRate = rate;
    c.bandwidth = m_bw.load();
    c.sf = m_sf.load();
    c.offsetHz = center - m_freqHz;
    c.carrierHz = m_freqHz;
    c.syncWord = lora::kMeshcoreSyncWord;
    m_rx.configure(c);
    m_other = 0;
}

void MeshcoreCollector::processBlock(const dsp::cf* x, size_t n)
{
    m_rx.processComplex(x, n);
    const lora::LoraRxStats s = m_rx.stats();
    m_detected.store(s.preambles);
    m_badCrc.store(s.badCrc + s.badHeaders);
}

void MeshcoreCollector::onPacket(const lora::LoraPacket& p)
{
    const auto pkt = lora::parseMeshcorePacket(p.frame.payload);
    if (!pkt || pkt->payloadType != lora::kMeshcorePayloadAdvert) {
        ++m_other;   // encrypted messages, acks, paths: no position to map
        return;
    }
    const auto adv = lora::parseMeshcoreAdvert(pkt->payload);
    if (!adv)
        return;
    lora::MeshcoreRadioInfo r;
    r.freqMhz = m_freqHz / 1e6;
    r.rssiDb = p.rssiDb;
    r.snrDb = p.snrDb;
    r.cfoHz = p.cfoHz;
    r.codingRate = p.frame.header.cr;
    const qint64 now = sampleTimeMs();
    const Event e = lora::meshcoreEvent(*adv, *pkt, r, now);
    // the same advert arrives again through every repeater that floods it
    if (seenRecently(m_recent, e.sourceId + QString::number(adv->timestamp), now, 60000))
        return;
    emitEvent(e);
}

// --------------------------------------------------------------- 433 MHz

IsmCollector::IsmCollector(QObject* parent) : RadioCollector(kSourceIsm, QStringLiteral("433 MHz"), parent) {}

double IsmCollector::centerHz() const
{
    const QList<double> f = frequencies();
    return (f.isEmpty() ? 433.92e6 : f.first()) + kOffsetHz;
}

void IsmCollector::configureChain(double rate, double center)
{
    m_freqHz = m_freqs.isEmpty() ? 433.92e6 : m_freqs.first();
    m_nco.reset();
    m_nco.setFrequency(center - m_freqHz, rate);   // the channel to 0 Hz
    const int decim = std::max(1, int(std::lround(rate / kDecodeRate)));
    m_decim.configure(dsp::designLowpass(8 * decim + 1, 0.4 * rate / decim, rate), decim);
    m_rtl = std::make_unique<decode::Rtl433>();
    m_rtl->configure(rate / decim, m_freqHz, [this](const QString& model, const QString& text) { onReport(model, text); });
}

void IsmCollector::processBlock(const dsp::cf* x, size_t n)
{
    if (!m_rtl)
        return;
    m_mixed.resize(n);
    m_nco.mix(x, m_mixed.data(), n);
    m_low.resize(n / size_t(std::max(1, m_decim.decimation())) + 2);
    const size_t m = m_decim.process(m_mixed.data(), n, m_low.data());
    m_rtl->process(m_low.data(), m);
}

void IsmCollector::onReport(const QString& model, const QString& text)
{
    const decode::Meaning mean = decode::meaning(model, text);
    if (mean.kind.isEmpty())
        return;
    const qint64 now = sampleTimeMs();
    noteDetected();
    // most sensors send each reading several times in a row
    if (seenRecently(m_recent, model + text, now, 10000))
        return;
    Event e;
    e.tsMs = now;
    e.source = kSourceIsm;
    e.freqMhz = m_freqHz / 1e6;
    static const QRegularExpression id(QStringLiteral("\\bid=(\\S+)"));
    const auto m = id.match(text);
    e.sourceId = m.hasMatch() ? QStringLiteral("%1 %2").arg(model, m.captured(1)) : model;
    e.name = e.sourceId;
    e.summary = mean.text;
    e.payload = {{QStringLiteral("protocol"), model}, {QStringLiteral("kind"), mean.kind}, {QStringLiteral("text"), text}};
    emitEvent(e);
}

UatCollector::UatCollector(QObject* parent) : RadioCollector(kSourceUat, QStringLiteral("UAT"), parent)
{
    m_demod.setCallbacks(
        [this](const adsb::UatReport& r, int) {
            const qint64 now = sampleTimeMs();
            noteDetected();
            if (now - m_lastExpire > 5000) {
                m_tracker.expire(now);
                m_lastExpire = now;
            }
            noteValid();   // a frame: one or two events, or none (no news)
            for (Event e : m_tracker.update(r.report, now)) {
                e.summary = QStringLiteral("UAT · ") + e.summary;
                emitEvent(e, false);
            }
        },
        [this](const adsb::UatUplink&, int) {
            noteDetected();
            noteValid();   // ground station: weather and flight information, not stored
            ++m_uplinks;
        });
}

double UatCollector::centerHz() const
{
    const QList<double> f = frequencies();
    return f.isEmpty() ? 978e6 : f.first();
}

void UatCollector::configureChain(double, double)
{
    m_demod.reset();
    m_tracker.freqMhz = (m_freqs.isEmpty() ? 978e6 : m_freqs.first()) / 1e6;
}

void UatCollector::processBlock(const dsp::cf* x, size_t n)
{
    m_demod.process(x, n);
}

} // namespace sdrint
