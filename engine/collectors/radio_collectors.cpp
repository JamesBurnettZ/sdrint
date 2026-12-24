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

Vdl2Collector::Vdl2Collector(QObject* parent) : RadioCollector(kSourceVdl2, QStringLiteral("VDL2"), parent) {}

double Vdl2Collector::centerFor(const QList<double>& f)
{
    if (f.isEmpty())
        return 136.8e6;
    const auto [lo, hi] = std::minmax_element(f.begin(), f.end());
    const double reach = 0.4 * kRate, middle = (*lo + *hi) / 2;
    // as far from every channel as it can be, up to 30 kHz (enough), and then near the middle
    double best = middle, bestGap = -1;
    for (double c = *hi - reach; c <= *lo + reach + 1; c += 2500) {
        double gap = 30000;
        for (double hz : f)
            gap = std::min(gap, std::abs(hz - c));
        if (gap > bestGap + 1 || (gap > bestGap - 1 && std::abs(c - middle) < std::abs(best - middle))) {
            best = c;
            bestGap = gap;
        }
    }
    return best;
}

double Vdl2Collector::centerHz() const
{
    return centerFor(frequencies());
}

void Vdl2Collector::configureChain(double rate, double center)
{
    m_channels.clear();
    const int d1 = std::max(1, int(std::lround(rate / (2 * adsb::kVdl2DemodRate))));
    const double mid = rate / d1;
    for (double hz : std::as_const(m_freqs)) {
        if (std::abs(hz - center) > 0.45 * rate)
            continue;   // not in what the dongle sends
        auto ch = std::make_unique<Channel>();
        ch->hz = hz;
        ch->nco.setFrequency(center - hz, rate);
        ch->first.configure(dsp::designLowpass(4 * d1 + 1, 30000, rate), d1);
        ch->second.configure(dsp::designLowpass(63, 10500, mid), 2);
        Channel* p = ch.get();
        ch->demod.setCallback([this, p](const adsb::Vdl2Frame& f) { onFrame(*p, f); });
        m_channels.push_back(std::move(ch));
    }
}

void Vdl2Collector::processBlock(const dsp::cf* x, size_t n)
{
    for (auto& ch : m_channels) {
        ch->mixed.resize(n);
        ch->nco.mix(x, ch->mixed.data(), n);
        ch->mid.resize(n / size_t(ch->first.decimation()) + 2);
        const size_t m = ch->first.process(ch->mixed.data(), n, ch->mid.data());
        ch->low.resize(m / 2 + 2);
        const size_t k = ch->second.process(ch->mid.data(), m, ch->low.data());
        ch->demod.process(ch->low.data(), k);
    }
}

void Vdl2Collector::onFrame(const Channel& ch, const adsb::Vdl2Frame& f)
{
    noteDetected();
    const qint64 now = sampleTimeMs();
    const adsb::Vdl2Address* plane = f.src.aircraft() ? &f.src : f.dst.aircraft() ? &f.dst : nullptr;
    if (!f.acars || !plane) {
        noteValid();   // link management, acknowledgements, ground station beacons: counted
        return;
    }
    const adsb::AcarsMessage& a = *f.acars;
    const QString hex = QStringLiteral("%1").arg(plane->addr, 6, 16, QLatin1Char('0')).toUpper();
    if (seenRecently(m_recent, hex + a.label + a.text, now, 30000)) {   // sent again when not acknowledged
        noteValid();
        return;
    }
    const bool fromPlane = plane == &f.src;
    const adsb::Vdl2Address& other = fromPlane ? f.dst : f.src;
    Event e;
    e.tsMs = now;
    e.source = kSourceAdsb;
    e.sourceId = hex;
    e.freqMhz = ch.hz / 1e6;
    QStringList s{QStringLiteral("VDL2"), QStringLiteral("ACARS %1").arg(a.label)};
    if (!a.registration.isEmpty())
        s << a.registration;
    if (!a.flight.isEmpty())
        s << QStringLiteral("flight %1").arg(a.flight);
    s << (fromPlane ? QStringLiteral("to the ground") : QStringLiteral("from the ground"));
    if (!a.text.isEmpty())
        s << a.text;
    e.summary = s.join(QStringLiteral(" · "));
    QJsonObject p{{QStringLiteral("link"), QStringLiteral("VDL2")},
                  {QStringLiteral("receiver"), kSourceVdl2},
                  {QStringLiteral("icao"), hex},
                  {QStringLiteral("event"), QStringLiteral("acars")},
                  {QStringLiteral("direction"), fromPlane ? QStringLiteral("downlink") : QStringLiteral("uplink")},
                  {QStringLiteral("ground_station"), QStringLiteral("%1").arg(other.addr, 6, 16, QLatin1Char('0')).toUpper()},
                  {QStringLiteral("label"), a.label},
                  {QStringLiteral("mode"), QString(QLatin1Char(a.mode))},
                  {QStringLiteral("block_id"), QString(QLatin1Char(a.blockId))}};
    if (!a.registration.isEmpty())
        p.insert(QStringLiteral("registration"), a.registration);
    if (!a.flight.isEmpty())
        p.insert(QStringLiteral("flight"), a.flight);
    if (!a.msgNo.isEmpty())
        p.insert(QStringLiteral("msg_no"), a.msgNo);
    if (!a.text.isEmpty())
        p.insert(QStringLiteral("text"), a.text);
    if (fromPlane && f.dst.aircraft() == false)
        p.insert(QStringLiteral("on_ground"), f.dst.status);
    e.payload = p;
    emitEvent(e);
}

} // namespace sdrint
