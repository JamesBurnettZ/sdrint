// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "core/export.h"

#include <QJsonDocument>
#include <QStringList>

namespace sdrint {

namespace {
QJsonValue optJson(const std::optional<double>& v)
{
    return v ? QJsonValue(*v) : QJsonValue(QJsonValue::Null);
}
QString optCsv(const std::optional<double>& v, int prec)
{
    return v ? QString::number(*v, 'f', prec) : QString();
}
} // namespace

QJsonObject eventToJson(const Event& e)
{
    QJsonObject o;
    o.insert(QStringLiteral("id"), e.id);
    o.insert(QStringLiteral("ts_utc"), isoUtc(e.tsMs));
    o.insert(QStringLiteral("source"), e.source);
    o.insert(QStringLiteral("source_id"), e.sourceId);
    o.insert(QStringLiteral("lat"), optJson(e.lat));
    o.insert(QStringLiteral("lon"), optJson(e.lon));
    o.insert(QStringLiteral("altitude_m"), optJson(e.altitudeM));
    o.insert(QStringLiteral("speed_kmh"), optJson(e.speedKmh));
    o.insert(QStringLiteral("heading_deg"), optJson(e.headingDeg));
    o.insert(QStringLiteral("freq_mhz"), e.freqMhz);
    o.insert(QStringLiteral("summary"), e.summary);
    o.insert(QStringLiteral("payload"), e.payload);
    return o;
}

QString csvField(const QString& s)
{
    if (s.contains(QLatin1Char(',')) || s.contains(QLatin1Char('"')) || s.contains(QLatin1Char('\n'))
        || s.contains(QLatin1Char('\r'))) {
        QString q = s;
        q.replace(QLatin1String("\""), QLatin1String("\"\""));
        return QLatin1Char('"') + q + QLatin1Char('"');
    }
    return s;
}

QString csvHeader()
{
    return QStringLiteral("id,ts_utc,source,source_id,lat,lon,altitude_m,speed_kmh,heading_deg,freq_mhz,summary,payload");
}

QString eventToCsvRow(const Event& e)
{
    QStringList f;
    f << QString::number(e.id) << isoUtc(e.tsMs) << e.source << csvField(e.sourceId)
      << optCsv(e.lat, 6) << optCsv(e.lon, 6) << optCsv(e.altitudeM, 1) << optCsv(e.speedKmh, 1)
      << optCsv(e.headingDeg, 1) << QString::number(e.freqMhz, 'f', 6) << csvField(e.summary)
      << csvField(QString::fromUtf8(QJsonDocument(e.payload).toJson(QJsonDocument::Compact)));
    return f.join(QLatin1Char(','));
}

bool writeCsv(QIODevice& out, const QList<Event>& events)
{
    QByteArray buf = csvHeader().toUtf8() + "\r\n";
    for (const Event& e : events)
        buf += eventToCsvRow(e).toUtf8() + "\r\n";
    return out.write(buf) == buf.size();
}

bool writeJsonLines(QIODevice& out, const QList<Event>& events)
{
    QByteArray buf;
    for (const Event& e : events)
        buf += QJsonDocument(eventToJson(e)).toJson(QJsonDocument::Compact) + '\n';
    return out.write(buf) == buf.size();
}

} // namespace sdrint
