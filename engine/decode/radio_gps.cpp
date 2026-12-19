// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "decode/radio_gps.h"

#include "core/geo.h"

#include <QDateTime>
#include <QRegularExpression>
#include <QTimeZone>
#include <algorithm>
#include <cmath>

namespace sdrint::decode {

void RadioGps::reset()
{
    m_src.clear();
    m_fixTime = 0;
    m_cur.reset();
}

std::optional<Event> RadioGps::line(const QString& text, const QString& protocol, const QString& from, qint64 nowMs)
{
    static const QRegularExpression src(QStringLiteral("\\bSRC\\((?:MNIS|24)\\): 0*(\\d+)"));
    static const QRegularExpression pos(QStringLiteral("Lat:.*\\((-?\\d+\\.\\d+), (-?\\d+\\.\\d+)\\)"));
    static const QRegularExpression speed(QStringLiteral("([\\d.]+) (?:km?/h|kph)"));
    static const QRegularExpression track(QStringLiteral("(?:Track|Dir|COG): (\\d+)"));
    // "SRC: 00012345; GPS: 38.123456°, -79.123456°;" (Harris radios)
    static const QRegularExpression degrees(QStringLiteral("\\bGPS: (-?\\d+\\.\\d+)[^\\d,;]*, (-?\\d+\\.\\d+)"));
    static const QRegularExpression sender(QStringLiteral("\\bSRC: 0*(\\d+|UNK)"));
    static const QRegularExpression radius(QStringLiteral("^Radius: (\\d+)m"));
    static const QRegularExpression time(QStringLiteral("^Time: (\\d{4})\\.(\\d\\d)\\.(\\d\\d) (\\d\\d):(\\d\\d):(\\d\\d)"));

    std::optional<Event> done;
    auto p = pos.match(text);
    QString named;   // in the same line
    if (!p.hasMatch()) {
        p = degrees.match(text);
        if (p.hasMatch())
            named = sender.match(text).captured(1);
    }
    const auto r = radius.match(text), sp = speed.match(text), tr = track.match(text);
    if (p.hasMatch()) {
        done = flush(nowMs);
        const QString id = named == QLatin1String("UNK") ? QString() : !named.isEmpty() ? named : m_src.isEmpty() ? from : m_src;
        const double lat = p.captured(1).toDouble(), lon = p.captured(2).toDouble();
        if (!id.isEmpty() && std::abs(lat) <= 90 && std::abs(lon) <= 180 && (std::abs(lat) > 0.01 || std::abs(lon) > 0.01)) {
            Event e;
            e.source = kSourceRadio;
            e.sourceId = protocol + QLatin1Char(' ') + id;
            e.name = id;
            e.lat = lat;
            e.lon = lon;
            e.payload[QStringLiteral("protocol")] = protocol;
            e.payload[QStringLiteral("radio_id")] = id;
            m_cur = e;
        }
    }
    if (m_cur && (p.hasMatch() || r.hasMatch() || sp.hasMatch() || tr.hasMatch())) {
        if (r.hasMatch())   // sent in centimetres, whatever the log says
            m_cur->payload[QStringLiteral("accuracy_m")] = r.captured(1).toDouble() / 100;
        if (sp.hasMatch())
            m_cur->speedKmh = sp.captured(1).toDouble();
        if (tr.hasMatch())
            m_cur->headingDeg = tr.captured(1).toDouble();
        return done;
    }
    if (m_cur && text.startsWith(QLatin1String("Altitude:")))
        return done;
    if (!done)
        done = flush(nowMs);
    if (const auto m = src.match(text); m.hasMatch()) {   // a new message
        m_fixTime = 0;
        m_src = m.captured(1);
    } else if (const auto m = time.match(text); m.hasMatch()) {
        const QDateTime t(QDate(m.captured(1).toInt(), m.captured(2).toInt(), m.captured(3).toInt()),
                          QTime(m.captured(4).toInt(), m.captured(5).toInt(), m.captured(6).toInt()), QTimeZone::utc());
        m_fixTime = t.isValid() ? t.toMSecsSinceEpoch() : 0;
    } else if (text.startsWith(QLatin1String("Sync:"))) {
        m_src.clear();
            m_fixTime = 0;
    }
    return done;
}

std::optional<Event> RadioGps::flush(qint64 nowMs)
{
    if (!m_cur)
        return std::nullopt;
    Event e = *m_cur;
    m_cur.reset();
    e.tsMs = nowMs;
    const bool ok = believable(e);
    const qint64 fix = m_fixTime;
    m_src.clear();
    m_fixTime = 0;
    if (!ok)
        return std::nullopt;
    QStringList s{QStringLiteral("%1 radio %2").arg(e.payload[QStringLiteral("protocol")].toString(), e.name)};
    if (e.speedKmh)
        s << QStringLiteral("%1 km/h").arg(std::lround(*e.speedKmh));
    if (fix) {
        e.payload[QStringLiteral("fix_time")] = isoUtc(fix);
        // a radio that has lost its GPS signal repeats its last position
        if (const qint64 min = (nowMs - fix) / 60000; min >= 3)
            s << QStringLiteral("position is %1 min old").arg(min);
    }
    e.summary = s.join(QStringLiteral(" · "));
    return e;
}

// Some messages arrive damaged, and the position with them: believe what is
// near this radio's last position, or the same place twice.
bool RadioGps::believable(const Event& e)
{
    const auto near = [&](const QHash<QString, Fix>& h) {
        const auto it = h.constFind(e.sourceId);
        return it != h.constEnd()
               && geo::distanceKm(it->lat, it->lon, *e.lat, *e.lon) < std::min(100.0, 2 + 0.06 * double(e.tsMs - it->ms) / 1000);
    };
    const Fix f{*e.lat, *e.lon, e.tsMs};
    if (near(m_good) || near(m_doubt)) {
        m_good.insert(e.sourceId, f);
        m_doubt.remove(e.sourceId);
        return true;
    }
    m_doubt.insert(e.sourceId, f);
    return false;
}

} // namespace sdrint::decode
