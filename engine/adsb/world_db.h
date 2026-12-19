// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Worldwide aircraft database: every aircraft known to the community ADS-B
// databases (about 650,000, civil and military, all countries), keyed by ICAO
// address, with registration, ICAO type code, description, operator, year and
// a military flag.
//
// It is not built into sdrint, because its sources do not allow
// redistribution: the user downloads it on this computer (Settings → Map
// data, or the Import button in Settings), and from then on it is used offline.
// Accepted inputs (gzip-compressed or not):
//  - ADS-B Exchange basic-ac-db.json.gz: one JSON object per line with
//    icao, reg, icaotype, year, manufacturer, model, ownop, faa_pia,
//    faa_ladd, short_type, mil;
//  - tar1090-db aircraft.csv.gz: icao;reg;type;flags;desc;year;ownop;
//    (flags: a string of 0/1, the first one military).
#pragma once

#include "adsb/aircraft_db.h"

#include <QByteArray>
#include <QList>
#include <QString>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>

namespace sdrint::adsb {

struct WorldAircraft {
    QString registration;
    QString typeCode;       // ICAO type designator, "B738"
    QString description;    // "BOEING 737-890"
    QString owner;          // operator
    QString shortType;      // ICAO aircraft description, "L2J" (land plane, 2 jets); "H..." = helicopter
    int year = 0;
    bool military = false;
};

class WorldAircraftDb {
public:
    struct BuildStats {
        int records = 0;
        int military = 0;
        QString format;     // "ADS-B Exchange" or "tar1090-db"
    };
    // Converts one of the inputs above (raw or gzip) into the compact
    // sdrint format. source: shown to the user ("ADS-B Exchange").
    static QByteArray build(const QByteArray& input, const QString& source, const QString& date, QString* error,
                            BuildStats* stats = nullptr);

    bool load(const QByteArray& data, QString* error = nullptr);
    bool loadFile(const QString& path, QString* error = nullptr);

    std::optional<WorldAircraft> lookup(uint32_t icao) const;
    // ICAO addresses whose registration matches (ignoring case, dashes, spaces)
    QList<uint32_t> findRegistration(const QString& tail) const;

    int size() const { return m_count; }
    int militaryCount() const { return m_military; }
    QString source() const { return m_source; }
    QString date() const { return m_date; }

    // the user's downloaded copy (<data dir>/world_aircraft.bin); thread safe
    static std::shared_ptr<const WorldAircraftDb> current();
    static void setCurrent(std::shared_ptr<const WorldAircraftDb> db);
    static QString savedPath(const QString& dataDir);
    static void loadDefault(const QString& dataDir);

    static constexpr int kMinRecords = 100000;   // sanity check for a download

private:
    static constexpr int kRecordSize = 20;   // icao 3, reg 3, type 3, desc 3, owner 3, short 3, year 1, flags 1
    QString str(const char* rec, int field) const;
    uint32_t icaoAt(int i) const;

    QByteArray m_strings;   // NUL-terminated UTF-8, offset 0 = ""
    QByteArray m_records;   // sorted by ICAO address
    QByteArray m_regIndex;  // record numbers (u32) sorted by normalized registration
    int m_count = 0;
    int m_military = 0;
    QString m_source, m_date;
};

// Whether an operator name is a company or an organisation rather than a
// private person (whose names sdrint does not keep).
bool looksLikeOrganisation(const QString& name);

} // namespace sdrint::adsb
