// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#pragma once

#include "adsb/aircraft_db.h"

#include <QHash>
#include <QMutex>
#include <QString>
#include <memory>
#include <optional>

namespace sdrint::adsb {

// One aircraft SDRInt learned from an internet ADS-B source (adsb.fi /
// adsb.lol) while the map's ADSB button was on.
struct LearnedAircraft {
    QString registration;   // "05-5140"
    QString typeCode;       // ICAO type designator, "C17"
    QString description;    // "BOEING C-17A Globemaster III"
    QString owner;          // operator; military aircraft only ("United States Air Force")
    bool military = false;
    QString source;         // "adsb.fi"
    qint64 learnedMs = 0;   // last time it was learned or confirmed

    bool hasInfo() const { return !typeCode.isEmpty() || !description.isEmpty() || !registration.isEmpty(); }
};

// The user's own aircraft database, built over time: types of military and
// foreign aircraft (which are not in the FAA registry) seen through the ADSB
// button. Stored only on this PC (<data dir>/learned_aircraft.json) and used
// offline afterwards. Thread safe.
class LearnedAircraftDb {
public:
    static LearnedAircraftDb& instance();

    // Records one aircraft; returns true when something new was learned.
    // US civil aircraft already in the FAA registry are skipped, and owners
    // are kept for military aircraft only.
    bool learn(uint32_t icao, const LearnedAircraft& a);
    std::optional<LearnedAircraft> lookup(uint32_t icao) const;
    // Aircraft whose registration matches (ignoring case, dashes and spaces).
    QList<uint32_t> findRegistration(const QString& tail) const;
    int size() const;
    int militaryCount() const;
    void clear();

    bool load(const QString& path);
    bool save(const QString& path) const;
    bool isDirty() const;

private:
    mutable QMutex m_mutex;
    QHash<uint32_t, LearnedAircraft> m_aircraft;
    mutable bool m_dirty = false;
};

// Everything SDRInt knows offline about an aircraft: the FAA registry first,
// then the downloaded worldwide database, then the learned database.
std::optional<AircraftInfo> lookupAircraft(uint32_t icao);
AircraftInfo toAircraftInfo(const LearnedAircraft& a);
struct WorldAircraft;
AircraftInfo toAircraftInfo(const WorldAircraft& a, const QString& source);

// "G-ABCD" / "gabcd" / "N 172 SP" -> "GABCD" / "N172SP"
QString normalizeTail(const QString& tail);

struct AircraftMatch {
    uint32_t icao = 0;
    std::optional<AircraftInfo> info;   // empty: a valid N-number not in the registry
};
// Offline search by tail number (US N-numbers through the FAA registry, any
// country through the learned database) or by ICAO address ("A1B2C3").
QList<AircraftMatch> findAircraft(const QString& query);

} // namespace sdrint::adsb
