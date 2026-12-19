// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#pragma once

#include "adsb/aircraft_db.h"
#include "adsb/modes.h"
#include "core/event.h"

#include <QHash>
#include <QList>
#include <optional>

namespace sdrint::adsb {

struct Aircraft {
    uint32_t icao = 0;
    QString callsign;
    QString category;           // emitter category ("A7" = helicopter), empty if not sent
    std::optional<double> lat, lon;
    std::optional<int> altitudeFt;
    std::optional<double> groundSpeedKt;
    std::optional<double> trackDeg;
    std::optional<int> verticalRateFpm;
    std::optional<int> squawk;
    qint64 firstSeenMs = 0;
    qint64 lastSeenMs = 0;
    qint64 lastPositionMs = 0;
    qint64 lastPositionEventMs = -(qint64(1) << 50);
    quint64 messages = 0;
    // last even/odd CPR frames
    std::optional<CprFrame> even, odd;
    qint64 evenMs = 0, oddMs = 0;
    bool stale = false;
    bool df19 = false;          // sent military extended squitters
    std::optional<AircraftInfo> registry;   // offline FAA registry or learned entry
    qint64 registryCheckedMs = 0;

    // addresses above 0xFFFFFF are not ICAO addresses (UAT anonymous / TIS-B
    // track ids): shown as "~" + 6 hex digits
    QString icaoHex() const
    {
        const QString h = QStringLiteral("%1").arg(icao & 0xFFFFFF, 6, 16, QLatin1Char('0')).toUpper();
        return icao > 0xFFFFFF ? QStringLiteral("~") + h : h;
    }
};

// A report that already carries a decoded position (978 MHz UAT).
struct DirectReport {
    uint32_t icao = 0;           // with bit 24 set for non-ICAO addresses
    QString callsign;
    QString category;
    std::optional<double> lat, lon;
    std::optional<int> altitudeFt;
    std::optional<double> groundSpeedKt, trackDeg;
    std::optional<int> verticalRateFpm;
    std::optional<int> squawk;
    QJsonObject extra;           // added to the event payload
};

// Per-aircraft state built from decoded messages.
// Emits a position event at most once every positionIntervalMs per aircraft,
// and an identification event whenever a callsign is first learned or changes.
class AircraftTracker {
public:
    qint64 positionIntervalMs = 5000;
    qint64 staleAfterMs = 60000;
    qint64 forgetAfterMs = 600000;
    qint64 pairWindowMs = 10000;      // even/odd frames must be this close for global CPR
    double freqMhz = 1090.0;

    void setHome(std::optional<double> lat, std::optional<double> lon);

    // Feed one decoded message; returns the events to store (possibly none).
    QList<Event> update(const Message& m, qint64 nowMs);
    QList<Event> update(const DirectReport& r, qint64 nowMs);
    // Marks aircraft stale after staleAfterMs and forgets very old ones.
    // Returns the ICAO addresses that just became stale.
    QList<uint32_t> expire(qint64 nowMs);

    const Aircraft* aircraft(uint32_t icao) const;
    QList<Aircraft> all() const { return m_aircraft.values(); }
    int count() const { return int(m_aircraft.size()); }
    int activeCount() const;
    void clear() { m_aircraft.clear(); }

private:
    bool resolvePosition(Aircraft& a, const CprFrame& f, qint64 nowMs);
    Event makeEvent(const Aircraft& a, qint64 nowMs, const QJsonObject& base, bool position) const;
    Aircraft& entry(uint32_t icao, qint64 nowMs);

    QHash<uint32_t, Aircraft> m_aircraft;
    std::optional<double> m_homeLat, m_homeLon;
};

} // namespace sdrint::adsb
