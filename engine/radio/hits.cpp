// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "radio/hits.h"

#include "core/event.h"

#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <algorithm>
#include <cmath>

namespace sdrint::radio {

namespace {
constexpr int kMaxHits = 5000;
qint64 nowMs() { return QDateTime::currentMSecsSinceEpoch(); }
} // namespace

QString Hit::widthClass() const
{
    if (widthHz <= 0)
        return {};
    return widthHz < 30000 ? QStringLiteral("Narrow") : widthHz < 300000 ? QStringLiteral("Wide") : QStringLiteral("Very wide");
}

QJsonObject Hit::toJson() const
{
    return {{QStringLiteral("id"), double(id)}, {QStringLiteral("service"), service}, {QStringLiteral("freqHz"), freqHz},
            {QStringLiteral("widthHz"), widthHz}, {QStringLiteral("mode"), modeName(mode)},
            {QStringLiteral("modulation"), modulation}, {QStringLiteral("protocol"), protocol},
            {QStringLiteral("confidence"), int(confidence)}, {QStringLiteral("snrDb"), snrDb},
            {QStringLiteral("peakDb"), peakDb}, {QStringLiteral("first"), double(firstMs)},
            {QStringLiteral("last"), double(lastMs)}, {QStringLiteral("seen"), seen}, {QStringLiteral("looks"), looks},
            {QStringLiteral("tries"), tries}, {QStringLiteral("new"), isNew}, {QStringLiteral("ignored"), ignored},
            {QStringLiteral("manual"), manual}, {QStringLiteral("note"), note},
            {QStringLiteral("channel"), int(channel)}, {QStringLiteral("channelChecked"), channelChecked},
            {QStringLiteral("markedControl"), markedControl}};
}

Hit Hit::fromJson(const QJsonObject& o)
{
    Hit h;
    h.id = quint64(o.value(QStringLiteral("id")).toDouble());
    h.service = o.value(QStringLiteral("service")).toString();
    h.freqHz = o.value(QStringLiteral("freqHz")).toDouble();
    h.widthHz = o.value(QStringLiteral("widthHz")).toDouble();
    h.mode = modeFromName(o.value(QStringLiteral("mode")).toString());
    h.modulation = o.value(QStringLiteral("modulation")).toString().left(64);
    h.protocol = o.value(QStringLiteral("protocol")).toString().left(64);
    h.confidence = Confidence(std::clamp(o.value(QStringLiteral("confidence")).toInt(), 0, 2));
    h.snrDb = o.value(QStringLiteral("snrDb")).toDouble();
    h.peakDb = o.value(QStringLiteral("peakDb")).toDouble();
    h.firstMs = qint64(o.value(QStringLiteral("first")).toDouble());
    h.lastMs = qint64(o.value(QStringLiteral("last")).toDouble());
    h.seen = o.value(QStringLiteral("seen")).toInt();
    h.looks = o.value(QStringLiteral("looks")).toInt();
    h.tries = o.value(QStringLiteral("tries")).toInt();
    h.isNew = o.value(QStringLiteral("new")).toBool();
    h.ignored = o.value(QStringLiteral("ignored")).toBool();
    h.manual = o.value(QStringLiteral("manual")).toBool();
    h.note = o.value(QStringLiteral("note")).toString().left(500);
    h.channel = decode::ChannelUse(std::clamp(o.value(QStringLiteral("channel")).toInt(), 0, 2));
    h.channelChecked = o.value(QStringLiteral("channelChecked")).toBool();
    h.markedControl = o.value(QStringLiteral("markedControl")).toBool();
    return h;
}

HitList::HitList(QObject* parent) : QObject(parent)
{
    m_notify.setSingleShot(true);
    m_notify.setInterval(250);
    connect(&m_notify, &QTimer::timeout, this, &HitList::changed);
    m_save.setSingleShot(true);
    m_save.setInterval(5000);
    connect(&m_save, &QTimer::timeout, this, &HitList::save);
    // the receivers that know their frequency: sweeps rarely catch their short bursts
    const std::pair<QString, const char*> services[] = {
        {kSourceAprs, "APRS"}, {kSourceAdsb, "ADS-B"}, {kSourceMesh, "Meshtastic"}, {kSourceMeshcore, "MeshCore"}};
    for (const auto& [src, label] : services) {
        Hit h;
        h.id = m_next++;
        h.service = src;
        h.protocol = QString::fromLatin1(label);
        h.confidence = Hit::Confirmed;
        h.isNew = false;
        m_hits.append(h);
    }
    Hit ism;
    ism.id = m_next++;
    ism.freqHz = 433.92e6;
    ism.protocol = QStringLiteral("ISM sensors");
    ism.confidence = Hit::Likely;
    ism.isNew = false;
    ism.manual = true;
    m_hits.append(ism);
}

void HitList::load(const QString& path)
{
    m_path = path;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return;
    QList<Hit> in;
    for (const QJsonValue& v : QJsonDocument::fromJson(f.readAll()).object().value(QStringLiteral("hits")).toArray()) {
        Hit h = Hit::fromJson(v.toObject());
        if (!h.manual && isDongleSpur(h.freqHz, h.widthHz))
            continue;   // taken for something else by an earlier version
        if (h.service.isEmpty() && validFrequency(h.freqHz) && in.size() < kMaxHits)
            in.append(h);
    }
    m_hits.removeIf([](const Hit& h) { return h.service.isEmpty(); });
    for (Hit& h : in) {
        h.id = m_next++;
        m_hits.append(h);
    }
    emit changed();
}

void HitList::save()
{
    m_save.stop();
    if (m_path.isEmpty())
        return;
    QJsonArray a;
    for (const Hit& h : std::as_const(m_hits))
        if (h.service.isEmpty())
            a.append(h.toJson());
    QSaveFile f(m_path);
    if (f.open(QIODevice::WriteOnly)) {
        f.write(QJsonDocument(QJsonObject{{QStringLiteral("version"), 1}, {QStringLiteral("hits"), a}}).toJson(QJsonDocument::Compact));
        f.commit();
    }
}

void HitList::touch()
{
    if (!m_notify.isActive())
        m_notify.start();
    if (!m_save.isActive())
        m_save.start();
}

Hit* HitList::get(quint64 id)
{
    for (Hit& h : m_hits)
        if (h.id == id)
            return &h;
    return nullptr;
}

const Hit* HitList::find(quint64 id) const { return const_cast<HitList*>(this)->get(id); }

const Hit* HitList::at(double hz, double tol) const
{
    const Hit* best = nullptr;
    for (const Hit& h : m_hits)
        if (h.service.isEmpty() && std::fabs(h.freqHz - hz) <= tol
            && (!best || std::fabs(h.freqHz - hz) < std::fabs(best->freqHz - hz)))
            best = &h;
    return best;
}

const Hit* HitList::service(const QString& source) const
{
    for (const Hit& h : m_hits)
        if (h.service == source)
            return &h;
    return nullptr;
}

quint64 HitList::add(double hz, Mode mode, bool manual)
{
    if (const Hit* h = at(hz, manual ? 1000 : 5000)) {
        if (manual) {
            get(h->id)->manual = true;
            get(h->id)->mode = mode;
            touch();
        }
        return h->id;
    }
    Hit h;
    h.id = m_next++;
    h.freqHz = hz;
    h.mode = mode;
    h.manual = manual;
    h.isNew = !manual;
    h.firstMs = nowMs();
    m_hits.append(h);
    touch();
    return h.id;
}

QList<quint64> HitList::swept(double lo, double hi, const std::vector<Peak>& peaks)
{
    const qint64 now = nowMs();
    QList<quint64> ids;
    for (const Peak& p : peaks) {
        const double f = snapFrequency(p.freqHz, p.widthHz);
        const double tol = std::max(4000.0, p.widthHz / 2);
        Hit* h = nullptr;
        for (Hit& x : m_hits)
            if (x.service.isEmpty() && std::fabs(x.freqHz - f) <= std::max(tol, x.widthHz / 2)
                && (!h || std::fabs(x.freqHz - f) < std::fabs(h->freqHz - f)))
                h = &x;
        if (h && ids.contains(h->id))
            continue;   // another part of the same signal
        if (!h) {
            if (m_hits.size() >= kMaxHits)
                continue;
            Hit n;
            n.id = m_next++;
            n.freqHz = f;
            n.mode = p.widthHz > 60000 && f > 87e6 && f < 108.5e6 ? Mode::Wfm : guessMode(f);
            n.firstMs = now;
            m_hits.append(n);
            h = &m_hits.last();
        }
        // a moment of a modulated signal leans to one side: averaged over the sweeps
        h->measuredHz = h->measuredHz > 0 ? h->measuredHz + (p.freqHz - h->measuredHz) / std::min(h->seen + 1, 20) : p.freqHz;
        if (!h->manual && h->confidence != Hit::Confirmed && !m_held.contains(h->id))
            h->freqHz = snapFrequency(h->measuredHz, p.widthHz);
        h->widthHz = h->widthHz > 0 ? 0.8 * h->widthHz + 0.2 * p.widthHz : p.widthHz;
        h->snrDb = p.snrDb;
        h->peakDb = std::max(h->peakDb, p.snrDb);
        h->lastMs = now;
        if (!h->firstMs)
            h->firstMs = now;
        ++h->seen;
        ids.append(h->id);
    }
    for (Hit& h : m_hits)
        if (h.service.isEmpty() && h.freqHz >= lo && h.freqHz <= hi && (h.seen > 0))
            ++h.looks;
    if (!ids.isEmpty())
        touch();
    return ids;
}

void HitList::identified(quint64 id, const QString& modulation, const QString& protocol, Hit::Confidence c)
{
    Hit* h = get(id);
    if (!h || !h->service.isEmpty())
        return;
    h->lastMs = nowMs();
    // a guess never replaces what a decoder has recognised
    if (c >= h->confidence) {
        if (!protocol.isEmpty())
            h->protocol = protocol;
        h->confidence = c;
        if (!modulation.isEmpty())
            h->modulation = modulation;
    }
    touch();
}

void HitList::place(quint64 id, double hz, double widthHz)
{
    Hit* h = get(id);
    if (!h || h->manual || m_held.contains(id))
        return;
    h->freqHz = h->measuredHz = hz;
    h->widthHz = widthHz;
    touch();
}

void HitList::tried(quint64 id)
{
    if (Hit* h = get(id)) {
        ++h->tries;
        h->lastTryMs = nowMs();
        touch();
    }
}

void HitList::hold(quint64 id, bool on)
{
    if (on)
        m_held.insert(id);
    else
        m_held.remove(id);
}

void HitList::setServiceFrequency(const QString& source, double hz)
{
    for (Hit& h : m_hits)
        if (h.service == source && h.freqHz != hz) {
            h.freqHz = hz;
            touch();
        }
}

void HitList::setIgnored(quint64 id, bool on)
{
    if (Hit* h = get(id)) {
        h->ignored = on;
        touch();
    }
}

void HitList::setNote(quint64 id, const QString& note)
{
    if (Hit* h = get(id)) {
        h->note = note.left(500);
        touch();
    }
}

void HitList::setChannel(quint64 id, decode::ChannelUse use, bool checked)
{
    Hit* h = get(id);
    if (!h || (use == decode::ChannelUse::Unknown && !checked))
        return;
    if (use != decode::ChannelUse::Unknown)   // systems move their control channel: the latest counts
        h->channel = use;
    h->channelChecked = h->channelChecked || checked;
    touch();
}

void HitList::markControl(quint64 id, bool on)
{
    if (Hit* h = get(id)) {
        h->markedControl = on;
        touch();
    }
}

void HitList::setMode(quint64 id, Mode m)
{
    if (Hit* h = get(id)) {
        h->mode = m;
        touch();
    }
}

void HitList::remove(quint64 id)
{
    m_hits.removeIf([id](const Hit& h) { return h.id == id && h.service.isEmpty(); });
    touch();
}

void HitList::clearFound()
{
    m_hits.removeIf([this](const Hit& h) { return h.service.isEmpty() && !h.ignored && !m_held.contains(h.id); });
    touch();
}

void HitList::clearIgnored()
{
    m_hits.removeIf([](const Hit& h) { return h.service.isEmpty() && h.ignored; });
    touch();
}

void HitList::markAllKnown()
{
    for (Hit& h : m_hits)
        h.isNew = false;
    touch();
}

void HitList::ignoreAllFound()
{
    for (Hit& h : m_hits)
        if (h.service.isEmpty() && !h.manual)
            h.ignored = true;
    touch();
}

} // namespace sdrint::radio
