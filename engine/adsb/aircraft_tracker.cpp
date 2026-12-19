// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "adsb/aircraft_tracker.h"

#include "adsb/category.h"
#include "adsb/learned_db.h"
#include "adsb/cpr.h"
#include "adsb/military.h"
#include "core/geo.h"

#include <cmath>

namespace sdrint::adsb {

namespace {
constexpr double kMaxLocalRangeKm = 333.0;   // 180 NM
constexpr double kMaxSpeedKmS = 0.5;         // implausible jump filter (~1800 km/h)
// A helicopter: emitter category A7, rotorcraft in the FAA registry, or a
// known helicopter type designator (military helicopters are rarely in the
// FAA registry, but learned ones carry a type code such as H60 or H47).
bool isRotorcraft(const Aircraft& a)
{
    if (isRotorcraftCategory(a.category))
        return true;
    return a.registry && (a.registry->rotorcraft() || isHelicopterType(a.registry->typeCode));
}

} // namespace

void AircraftTracker::setHome(std::optional<double> lat, std::optional<double> lon)
{
    m_homeLat = lat;
    m_homeLon = lon;
}

bool AircraftTracker::resolvePosition(Aircraft& a, const CprFrame& f, qint64 nowMs)
{
    std::optional<cpr::LatLon> pos;
    // 1. global decode from a recent even/odd pair
    if (a.even && a.odd && std::llabs(a.evenMs - a.oddMs) <= pairWindowMs)
        pos = cpr::decodeGlobal(a.even->lat, a.even->lon, a.odd->lat, a.odd->lon, f.odd);
    // 2. local decode relative to the aircraft's own recent position
    if (!pos && a.lat && a.lon && nowMs - a.lastPositionMs < 60000)
        pos = cpr::decodeLocal(f.lat, f.lon, f.odd, *a.lat, *a.lon);
    // 3. local decode relative to the home position
    if (!pos && m_homeLat && m_homeLon) {
        const cpr::LatLon p = cpr::decodeLocal(f.lat, f.lon, f.odd, *m_homeLat, *m_homeLon);
        if (geo::distanceKm(*m_homeLat, *m_homeLon, p.lat, p.lon) <= kMaxLocalRangeKm)
            pos = p;
    }
    if (!pos)
        return false;
    // reject implausible jumps from the previous position
    if (a.lat && a.lon && a.lastPositionMs > 0) {
        const double dt = std::max(1.0, (nowMs - a.lastPositionMs) / 1000.0);
        const double d = geo::distanceKm(*a.lat, *a.lon, pos->lat, pos->lon);
        if (d / dt > kMaxSpeedKmS && d > 5.0)
            return false;
    }
    a.lat = pos->lat;
    a.lon = pos->lon;
    a.lastPositionMs = nowMs;
    return true;
}

Event AircraftTracker::makeEvent(const Aircraft& a, qint64 nowMs, const QJsonObject& base, bool position) const
{
    Event e;
    e.tsMs = nowMs;
    e.source = kSourceAdsb;
    e.sourceId = a.icaoHex();
    e.name = a.callsign;
    e.freqMhz = freqMhz;
    if (position) {
        e.lat = a.lat;
        e.lon = a.lon;
    }
    if (a.altitudeFt)
        e.altitudeM = *a.altitudeFt * 0.3048;
    if (a.groundSpeedKt)
        e.speedKmh = *a.groundSpeedKt * 1.852;
    e.headingDeg = a.trackDeg;

    QJsonObject p = base;
    p.insert(QStringLiteral("icao"), a.icaoHex());
    if (!a.callsign.isEmpty())
        p.insert(QStringLiteral("callsign"), a.callsign);
    p.insert(QStringLiteral("name"), a.callsign);
    if (a.lat && a.lon) {
        p.insert(QStringLiteral("lat"), *a.lat);
        p.insert(QStringLiteral("lon"), *a.lon);
    }
    if (a.altitudeFt)
        p.insert(QStringLiteral("altitude_ft"), *a.altitudeFt);
    if (a.groundSpeedKt)
        p.insert(QStringLiteral("ground_speed_kt"), *a.groundSpeedKt);
    if (a.trackDeg)
        p.insert(QStringLiteral("track_deg"), *a.trackDeg);
    if (a.verticalRateFpm)
        p.insert(QStringLiteral("vertical_rate_fpm"), *a.verticalRateFpm);
    if (a.squawk)
        p.insert(QStringLiteral("squawk"), QStringLiteral("%1").arg(*a.squawk, 4, 10, QLatin1Char('0')));
    if (!a.category.isEmpty()) {
        p.insert(QStringLiteral("category"), a.category);
        p.insert(QStringLiteral("category_desc"), emitterCategoryName(a.category));
    }
    if (a.registry) {
        const AircraftInfo& r = *a.registry;
        if (!r.registration.isEmpty())
            p.insert(QStringLiteral("registration"), r.registration);
        if (!r.aircraft().isEmpty())
            p.insert(QStringLiteral("aircraft"), r.aircraft());
        if (r.year)
            p.insert(QStringLiteral("year"), r.year);
        if (!r.owner.isEmpty())
            p.insert(QStringLiteral("owner"), r.owner);
        if (!faaTypeName(r.faaType).isEmpty())
            p.insert(QStringLiteral("aircraft_type"), faaTypeName(r.faaType));
        if (!faaEngineName(r.engineType).isEmpty())
            p.insert(QStringLiteral("engine"), faaEngineName(r.engineType));
        p.insert(QStringLiteral("aircraft_source"), r.source);
        if (!r.typeCode.isEmpty())
            p.insert(QStringLiteral("type_code"), r.typeCode);
    }
    if (isRotorcraft(a))
        p.insert(QStringLiteral("rotorcraft"), true);
    p.insert(QStringLiteral("messages"), double(a.messages));
    QString mil = militaryReason(a.icao, a.callsign, a.df19);
    if (mil.isEmpty() && a.registry && a.registry->military)
        mil = QStringLiteral("flagged military (%1)").arg(a.registry->source);
    if (!mil.isEmpty()) {
        p.insert(QStringLiteral("military"), true);
        p.insert(QStringLiteral("military_reason"), mil);
    }
    p.insert(QStringLiteral("event"), position ? QStringLiteral("position") : QStringLiteral("identification"));
    e.payload = p;

    QStringList parts;
    parts << (a.callsign.isEmpty() ? a.icaoHex() : a.callsign);
    if (a.registry && !a.registry->aircraft().isEmpty())
        parts << a.registry->aircraft();
    if (isRotorcraft(a))
        parts << QStringLiteral("Helicopter");
    if (a.altitudeFt)
        parts << QStringLiteral("%1 ft").arg(*a.altitudeFt);
    if (a.groundSpeedKt)
        parts << QStringLiteral("%1 kt").arg(*a.groundSpeedKt, 0, 'f', 0);
    if (a.trackDeg)
        parts << QStringLiteral("%1°").arg(*a.trackDeg, 0, 'f', 0);
    if (a.verticalRateFpm && *a.verticalRateFpm != 0)
        parts << QStringLiteral("%1%2 fpm").arg(*a.verticalRateFpm > 0 ? QStringLiteral("+") : QString()).arg(*a.verticalRateFpm);
    if (!position)
        parts.prepend(QStringLiteral("Ident"));
    if (!mil.isEmpty())
        parts.prepend(QStringLiteral("MIL"));
    e.summary = parts.join(QStringLiteral(" · "));
    return e;
}

Aircraft& AircraftTracker::entry(uint32_t icao, qint64 nowMs)
{
    auto it = m_aircraft.find(icao);
    if (it == m_aircraft.end()) {
        Aircraft a;
        a.icao = icao;
        a.firstSeenMs = nowMs;
        it = m_aircraft.insert(icao, a);
    }
    Aircraft& a = it.value();
    // offline aircraft details (FAA registry, then learned aircraft); retried
    // now and then, as the learned database grows while SDRInt runs
    if (icao <= 0xFFFFFF && !a.registry && (a.registryCheckedMs == 0 || nowMs - a.registryCheckedMs >= 60000)) {
        a.registryCheckedMs = nowMs;
        a.registry = lookupAircraft(icao);
    }
    return a;
}

QList<Event> AircraftTracker::update(const DirectReport& r, qint64 nowMs)
{
    QList<Event> out;
    if (r.icao == 0)
        return out;
    Aircraft& a = entry(r.icao, nowMs);
    a.lastSeenMs = nowMs;
    a.stale = false;
    ++a.messages;
    if (r.altitudeFt)
        a.altitudeFt = r.altitudeFt;
    if (r.squawk)
        a.squawk = r.squawk;
    if (r.groundSpeedKt)
        a.groundSpeedKt = r.groundSpeedKt;
    if (r.trackDeg)
        a.trackDeg = r.trackDeg;
    if (r.verticalRateFpm)
        a.verticalRateFpm = r.verticalRateFpm;
    const bool newCategory = !r.category.isEmpty() && r.category != a.category;
    if (newCategory)
        a.category = r.category;
    if ((!r.callsign.isEmpty() && r.callsign != a.callsign) || (newCategory && !a.callsign.isEmpty())) {
        if (!r.callsign.isEmpty())
            a.callsign = r.callsign;
        out.append(makeEvent(a, nowMs, r.extra, false));
    }
    if (r.lat && r.lon) {
        bool plausible = true;
        if (a.lat && a.lon && a.lastPositionMs > 0) {
            const double dt = std::max(1.0, (nowMs - a.lastPositionMs) / 1000.0);
            const double d = geo::distanceKm(*a.lat, *a.lon, *r.lat, *r.lon);
            plausible = !(d / dt > kMaxSpeedKmS && d > 5.0);
        }
        if (plausible) {
            a.lat = r.lat;
            a.lon = r.lon;
            a.lastPositionMs = nowMs;
            if (nowMs - a.lastPositionEventMs >= positionIntervalMs) {
                a.lastPositionEventMs = nowMs;
                out.append(makeEvent(a, nowMs, r.extra, true));
            }
        }
    }
    return out;
}

QList<Event> AircraftTracker::update(const Message& m, qint64 nowMs)
{
    QList<Event> out;
    if (m.icao == 0)
        return out;
    Aircraft& a = entry(m.icao, nowMs);
    a.lastSeenMs = nowMs;
    a.stale = false;
    ++a.messages;
    if (m.df == 19)
        a.df19 = true;

    if (m.altitudeFt)
        a.altitudeFt = m.altitudeFt;
    if (m.squawk)
        a.squawk = m.squawk;
    if (m.groundSpeedKt)
        a.groundSpeedKt = m.groundSpeedKt;
    if (m.trackDeg)
        a.trackDeg = m.trackDeg;
    else if (m.headingDeg)
        a.trackDeg = m.headingDeg;
    if (m.verticalRateFpm)
        a.verticalRateFpm = m.verticalRateFpm;

    const bool newCategory = !m.category.isEmpty() && m.category != a.category;
    if (newCategory)
        a.category = m.category;
    if ((!m.callsign.isEmpty() && m.callsign != a.callsign) || (newCategory && !a.callsign.isEmpty())) {
        if (!m.callsign.isEmpty())
            a.callsign = m.callsign;
        out.append(makeEvent(a, nowMs, m.toJson(), false));
    }

    if (m.cpr) {
        if (m.cpr->odd) {
            a.odd = m.cpr;
            a.oddMs = nowMs;
        } else {
            a.even = m.cpr;
            a.evenMs = nowMs;
        }
        if (resolvePosition(a, *m.cpr, nowMs) && nowMs - a.lastPositionEventMs >= positionIntervalMs) {
            a.lastPositionEventMs = nowMs;
            out.append(makeEvent(a, nowMs, m.toJson(), true));
        }
    }
    return out;
}

QList<uint32_t> AircraftTracker::expire(qint64 nowMs)
{
    QList<uint32_t> stale;
    for (auto it = m_aircraft.begin(); it != m_aircraft.end();) {
        Aircraft& a = it.value();
        if (nowMs - a.lastSeenMs > forgetAfterMs) {
            it = m_aircraft.erase(it);
            continue;
        }
        if (!a.stale && nowMs - a.lastSeenMs > staleAfterMs) {
            a.stale = true;
            stale.append(a.icao);
        }
        ++it;
    }
    return stale;
}

const Aircraft* AircraftTracker::aircraft(uint32_t icao) const
{
    auto it = m_aircraft.constFind(icao);
    return it == m_aircraft.cend() ? nullptr : &it.value();
}

int AircraftTracker::activeCount() const
{
    int n = 0;
    for (const Aircraft& a : m_aircraft)
        n += a.stale ? 0 : 1;
    return n;
}

} // namespace sdrint::adsb
