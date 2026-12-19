// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "collectors/radio_collectors.h"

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

} // namespace sdrint
