// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "adsb/learned_db.h"

#include "adsb/category.h"
#include "adsb/world_db.h"

#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <algorithm>

namespace sdrint::adsb {

LearnedAircraftDb& LearnedAircraftDb::instance()
{
    static LearnedAircraftDb db;
    return db;
}

bool LearnedAircraftDb::learn(uint32_t icao, const LearnedAircraft& in)
{
    if (icao == 0 || icao > 0xFFFFFF || !in.hasInfo())
        return false;
    // the FAA registry already covers US civil aircraft
    if (!in.military) {
        if (const auto faa = AircraftDb::current(); faa && faa->lookup(icao))
            return false;
    }
    LearnedAircraft a = in;
    a.registration = a.registration.trimmed();
    a.typeCode = a.typeCode.trimmed().toUpper();
    a.description = a.description.simplified();
    a.owner = a.military ? a.owner.simplified() : QString();   // no owners of private aircraft
    QMutexLocker lock(&m_mutex);
    auto it = m_aircraft.find(icao);
    if (it == m_aircraft.end()) {
        m_aircraft.insert(icao, a);
        m_dirty = true;
        return true;
    }
    LearnedAircraft& old = it.value();
    bool changed = false;
    auto take = [&changed](QString& dst, const QString& src) {
        if (!src.isEmpty() && dst != src) {
            dst = src;
            changed = true;
        }
    };
    take(old.registration, a.registration);
    take(old.typeCode, a.typeCode);
    take(old.description, a.description);
    take(old.owner, a.owner);
    if (a.military && !old.military) {
        old.military = true;
        changed = true;
    }
    old.source = a.source;
    // refresh the date at most once a day, so the file is not rewritten all the time
    if (changed || a.learnedMs - old.learnedMs > 86400000) {
        old.learnedMs = a.learnedMs;
        m_dirty = true;
    }
    return changed;
}

std::optional<LearnedAircraft> LearnedAircraftDb::lookup(uint32_t icao) const
{
    QMutexLocker lock(&m_mutex);
    const auto it = m_aircraft.constFind(icao);
    if (it == m_aircraft.cend())
        return std::nullopt;
    return it.value();
}

QList<uint32_t> LearnedAircraftDb::findRegistration(const QString& tail) const
{
    const QString want = normalizeTail(tail);
    QList<uint32_t> out;
    if (want.isEmpty())
        return out;
    QMutexLocker lock(&m_mutex);
    for (auto it = m_aircraft.cbegin(); it != m_aircraft.cend(); ++it)
        if (normalizeTail(it.value().registration) == want)
            out.append(it.key());
    std::sort(out.begin(), out.end());
    return out;
}

int LearnedAircraftDb::size() const
{
    QMutexLocker lock(&m_mutex);
    return int(m_aircraft.size());
}

int LearnedAircraftDb::militaryCount() const
{
    QMutexLocker lock(&m_mutex);
    int n = 0;
    for (const LearnedAircraft& a : m_aircraft)
        n += a.military;
    return n;
}

void LearnedAircraftDb::clear()
{
    QMutexLocker lock(&m_mutex);
    m_aircraft.clear();
    m_dirty = true;
}

bool LearnedAircraftDb::isDirty() const
{
    QMutexLocker lock(&m_mutex);
    return m_dirty;
}

bool LearnedAircraftDb::load(const QString& path)
{
    QFile f(path);
    QHash<uint32_t, LearnedAircraft> loaded;
    if (f.open(QIODevice::ReadOnly)) {
        const QJsonArray list = QJsonDocument::fromJson(f.readAll()).object().value(QStringLiteral("aircraft")).toArray();
        for (const QJsonValue& v : list) {
            const QJsonObject o = v.toObject();
            bool ok = false;
            const uint32_t icao = o.value(QStringLiteral("hex")).toString().toUInt(&ok, 16);
            if (!ok || icao == 0)
                continue;
            LearnedAircraft a;
            a.registration = o.value(QStringLiteral("reg")).toString();
            a.typeCode = o.value(QStringLiteral("type")).toString();
            a.description = o.value(QStringLiteral("desc")).toString();
            a.owner = o.value(QStringLiteral("owner")).toString();
            a.military = o.value(QStringLiteral("mil")).toBool();
            a.source = o.value(QStringLiteral("source")).toString();
            a.learnedMs = qint64(o.value(QStringLiteral("learned")).toDouble());
            loaded.insert(icao, a);
        }
    }
    QMutexLocker lock(&m_mutex);
    m_aircraft = loaded;
    m_dirty = false;
    return !loaded.isEmpty();
}

bool LearnedAircraftDb::save(const QString& path) const
{
    QJsonArray list;
    {
        QMutexLocker lock(&m_mutex);
        QList<uint32_t> keys = m_aircraft.keys();
        std::sort(keys.begin(), keys.end());
        for (uint32_t icao : keys) {
            const LearnedAircraft& a = m_aircraft[icao];
            QJsonObject o;
            o.insert(QStringLiteral("hex"), QStringLiteral("%1").arg(icao, 6, 16, QLatin1Char('0')).toUpper());
            if (!a.registration.isEmpty())
                o.insert(QStringLiteral("reg"), a.registration);
            if (!a.typeCode.isEmpty())
                o.insert(QStringLiteral("type"), a.typeCode);
            if (!a.description.isEmpty())
                o.insert(QStringLiteral("desc"), a.description);
            if (!a.owner.isEmpty())
                o.insert(QStringLiteral("owner"), a.owner);
            if (a.military)
                o.insert(QStringLiteral("mil"), true);
            o.insert(QStringLiteral("source"), a.source);
            o.insert(QStringLiteral("learned"), double(a.learnedMs));
            list.append(o);
        }
    }
    QJsonObject root;
    root.insert(QStringLiteral("about"), QStringLiteral("SDRInt learned aircraft: types seen through the map's ADSB button. "
                                                        "Stored on this PC only."));
    root.insert(QStringLiteral("aircraft"), list);
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly))
        return false;
    f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    if (!f.commit())
        return false;
    QMutexLocker lock(&m_mutex);
    m_dirty = false;
    return true;
}

AircraftInfo toAircraftInfo(const LearnedAircraft& a)
{
    AircraftInfo i;
    i.registration = a.registration;
    i.model = !a.description.isEmpty() ? a.description : a.typeCode;
    i.typeCode = a.typeCode;
    i.owner = a.owner;
    i.military = a.military;
    if (isHelicopterType(a.typeCode))
        i.faaType = 6;
    const QString when = a.learnedMs ? QDateTime::fromMSecsSinceEpoch(a.learnedMs).toString(QStringLiteral("yyyy-MM-dd")) : QString();
    i.source = when.isEmpty() ? QStringLiteral("learned from %1").arg(a.source)
                              : QStringLiteral("learned from %1 on %2").arg(a.source, when);
    return i;
}

AircraftInfo toAircraftInfo(const WorldAircraft& a, const QString& source)
{
    AircraftInfo i;
    i.registration = a.registration;
    i.model = !a.description.isEmpty() ? a.description : a.typeCode;
    i.typeCode = a.typeCode;
    i.owner = a.owner;
    i.year = a.year;
    i.military = a.military;
    // ICAO aircraft description, e.g. "L2J": land plane, 2 engines, jet
    const QString st = a.shortType;
    const QChar kind = st.isEmpty() ? QChar() : st[0];
    const int engines = st.size() >= 2 && st[1].isDigit() ? st[1].digitValue() : -1;
    const QChar eng = st.size() >= 3 ? st[2].toUpper() : QChar();
    if (kind == QLatin1Char('L') || kind == QLatin1Char('A') || kind == QLatin1Char('S'))
        i.faaType = engines == 0 ? 1 : engines == 1 ? 4 : engines > 1 ? 5 : 0;
    else if (kind == QLatin1Char('H'))
        i.faaType = 6;
    else if (kind == QLatin1Char('G'))
        i.faaType = engines == 0 ? 1 : 9;   // gyrocopter; unpowered: glider
    else if (kind == QLatin1Char('T'))
        i.faaType = 10;   // tiltrotor
    else if (kind == QLatin1Char('B'))
        i.faaType = 2;
    else if (kind == QLatin1Char('P'))
        i.faaType = 8;
    if (i.faaType == 0 && isHelicopterType(a.typeCode))
        i.faaType = 6;
    if (engines > 0)
        i.engines = engines;
    if (eng == QLatin1Char('P'))
        i.engineType = 1;
    else if (eng == QLatin1Char('T'))
        i.engineType = i.faaType == 6 ? 3 : 2;   // turboshaft / turboprop
    else if (eng == QLatin1Char('J'))
        i.engineType = 12;
    else if (eng == QLatin1Char('E'))
        i.engineType = 10;
    i.source = source;
    return i;
}

std::optional<AircraftInfo> lookupAircraft(uint32_t icao)
{
    const auto world = WorldAircraftDb::current();
    std::optional<WorldAircraft> w;
    if (world)
        w = world->lookup(icao);
    if (const auto faa = AircraftDb::current()) {
        if (auto r = faa->lookup(icao)) {
            // the FAA registry has the most detail; the worldwide database adds the ICAO type
            if (w && r->typeCode.isEmpty())
                r->typeCode = w->typeCode;
            if (w && w->military) {
                r->military = true;
                r->source += QStringLiteral(", military per %1").arg(world->source());
            }
            return r;
        }
    }
    if (w)
        return toAircraftInfo(*w, QStringLiteral("%1 database (%2)").arg(world->source(), world->date()));
    if (const auto l = LearnedAircraftDb::instance().lookup(icao))
        return toAircraftInfo(*l);
    return std::nullopt;
}

QString normalizeTail(const QString& tail)
{
    QString out;
    for (const QChar c : tail)
        if (c.isLetterOrNumber())
            out += c.toUpper();
    return out;
}

QList<AircraftMatch> findAircraft(const QString& query)
{
    QList<AircraftMatch> out;
    auto add = [&](uint32_t icao, bool keepEmpty) {
        for (const AircraftMatch& m : out)
            if (m.icao == icao)
                return;
        AircraftMatch m;
        m.icao = icao;
        m.info = lookupAircraft(icao);
        if (m.info || keepEmpty)
            out.append(m);
    };
    QString q = query.trimmed();
    if (q.isEmpty() || q.size() > 32)
        return out;
    if (const uint32_t icao = icaoFromNNumber(q))
        add(icao, true);
    if (const auto world = WorldAircraftDb::current())
        for (uint32_t icao : world->findRegistration(q))
            add(icao, false);
    for (uint32_t icao : LearnedAircraftDb::instance().findRegistration(q))
        add(icao, false);
    // an ICAO address: "A1B2C3", "0xA1B2C3" or "~A1B2C3"
    QString hex = q;
    if (hex.startsWith(QLatin1Char('~')))
        hex.remove(0, 1);
    else if (hex.startsWith(QLatin1String("0x"), Qt::CaseInsensitive))
        hex.remove(0, 2);
    bool ok = false;
    const uint32_t icao = hex.size() == 6 ? hex.toUInt(&ok, 16) : 0;
    if (ok && icao > 0)
        add(icao, false);
    return out;
}

} // namespace sdrint::adsb
