// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "core/event.h"

#include <QDateTime>
#include <QTimeZone>

namespace sdrint {

const QStringList& allSourceIds()
{
    static const QStringList s{kSourceAprs, kSourceAdsb, kSourceMesh, kSourceMeshcore, kSourceIsm, kSourceUat, kSourceVdl2};
    return s;
}

QString eventSourceOf(const QString& receiver)
{
    return receiver == kSourceUat || receiver == kSourceVdl2 ? kSourceAdsb : receiver;
}

bool isContact(const Event& e)
{
    if (e.hasPosition())
        return true;
    const QJsonObject& p = e.payload;
    auto has = [&p](const char* k) { return p.contains(QLatin1String(k)); };
    if (e.source == kSourceVoice)   // somebody talked, unless it was only a carrier
        return p.value(QStringLiteral("speech")).toBool(true);
    if (e.source == kSourceAprs) {
        const QString t = p.value(QStringLiteral("type")).toString();
        return t == QLatin1String("position") || t == QLatin1String("mic-e") || t == QLatin1String("object") || t == QLatin1String("item")
               || t == QLatin1String("weather") || t == QLatin1String("message") || t == QLatin1String("status") || has("weather");
    }
    if (e.source == kSourceAdsb)   // a call sign, a position or a message (VDL2)
        return !e.name.isEmpty() || has("callsign") || p.value(QStringLiteral("event")).toString() == QLatin1String("acars");
    if (e.source == kSourceMesh) {
        if (!p.value(QStringLiteral("decrypted")).toBool())
            return false;   // only that something was sent
        return !e.name.isEmpty() || has("text") || has("temperature_C") || has("humidity") || has("pressure_hpa");
    }
    if (e.source == kSourceMeshcore)
        return !e.name.isEmpty();
    if (e.source == kSourceIsm || e.source == kSourceRadio) {
        const QString k = p.value(QStringLiteral("kind")).toString();
        return !k.isEmpty();
    }
    return !e.name.isEmpty();
}

QString receiverOf(const Event& e)
{
    const QString r = e.payload.value(QStringLiteral("receiver")).toString();
    return r.isEmpty() ? e.source : r;
}

const QStringList& eventSourceIds()
{
    // in the order of EventFilter's bits
    static const QStringList s{kSourceAprs, kSourceAdsb, kSourceMesh, kSourceMeshcore, kSourceRadio, kSourceIsm, kSourceVoice};
    return s;
}

int sourceBit(const QString& source)
{
    const int i = int(eventSourceIds().indexOf(source));
    return i < 0 ? 0 : 1 << i;
}

bool EventFilter::matches(const Event& e, qint64 nowMs) const
{
    const int bit = sourceBit(e.source);
    if (bit && !(sources & bit))
        return false;
    if (onlyWithPosition && !e.hasPosition())
        return false;
    if (!station.isEmpty() && (e.sourceId != station || e.source != stationSource))
        return false;
    if (sinceMs > 0 && e.tsMs <= sinceMs)
        return false;
    if (windowMs > 0 && e.tsMs < nowMs - windowMs)
        return false;
    if (!text.isEmpty()) {
        if (!e.sourceId.contains(text, Qt::CaseInsensitive)
            && !e.summary.contains(text, Qt::CaseInsensitive))
            return false;
    }
    return true;
}

QString isoUtc(qint64 ms)
{
    // toUTC() gives Qt::UTC on every Qt version, which ISO formats as "Z"
    return QDateTime::fromMSecsSinceEpoch(ms).toUTC().toString(Qt::ISODateWithMs);
}

qint64 parseIsoUtc(const QString& s)
{
    QDateTime dt = QDateTime::fromString(s, Qt::ISODateWithMs);
    if (!dt.isValid())
        dt = QDateTime::fromString(s, Qt::ISODate);
    if (!dt.isValid())
        return 0;
    if (dt.timeSpec() == Qt::LocalTime) {   // no zone in the text: it is UTC
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
        dt.setTimeZone(QTimeZone(QTimeZone::UTC));
#else
        dt.setTimeSpec(Qt::UTC);
#endif
    }
    return dt.toMSecsSinceEpoch();
}

qint64 nowUtcMs()
{
    return QDateTime::currentMSecsSinceEpoch();
}

} // namespace sdrint
