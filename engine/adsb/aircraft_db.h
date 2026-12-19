// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace sdrint::adsb {

// US N-number for an ICAO address in the US civil block (A00001-ADF7C7),
// e.g. 0xA00001 -> "N1". Empty outside that block. The mapping is the
// FAA's fixed numbering, so it needs no database.
QString nNumberFromIcao(uint32_t icao);
// The reverse: "N172SP" (or "172SP", any case) -> its ICAO address; 0 when
// the text is not a valid US N-number.
uint32_t icaoFromNNumber(const QString& tail);

// What the offline aircraft database knows about one aircraft.
struct AircraftInfo {
    QString registration;   // "N12345"
    QString manufacturer;   // "CESSNA"
    QString model;          // "172S"
    int year = 0;           // year built, 0 = unknown
    int faaType = 0;        // FAA aircraft type, see faaTypeName (6 = rotorcraft)
    int engineType = -1;    // FAA engine type, see faaEngineName
    int engines = 0;
    int seats = 0;
    int weightClass = 0;    // 1: under 12,500 lb, 2: 12,500-19,999 lb, 3: 20,000 lb and over, 4: UAV under 55 lb
    QString owner;          // companies and government only; private owners are not stored
    QString typeCode;       // ICAO type designator ("C17"), learned aircraft only
    QString source;         // "FAA registry" or "learned from adsb.fi on 2026-11-18"
    bool military = false;  // learned aircraft flagged military by the internet source

    QString aircraft() const;   // "CESSNA 172S"
    bool rotorcraft() const { return faaType == 6; }
};

QString faaTypeName(int t);     // 4 -> "Fixed wing, single engine"
QString faaEngineName(int t);   // 5 -> "Turbofan"

// Offline aircraft database built from the FAA Releasable Aircraft Database
// (US civil registry, public domain). Lookup is by ICAO address.
class AircraftDb {
public:
    // Converts MASTER.txt and ACFTREF.txt from the FAA download into the
    // compact SDRInt format. Owners who are individuals (or partnerships /
    // co-owners) are left out; only company and government owners are kept.
    static QByteArray buildFromFaa(const QString& masterPath, const QString& acftrefPath, QString* error,
                                   int* count = nullptr);

    bool load(const QByteArray& data, QString* error = nullptr);
    bool loadFile(const QString& path, QString* error = nullptr);

    std::optional<AircraftInfo> lookup(uint32_t icao) const;
    int size() const { return int(m_records.size() / kRecordSize); }
    QString dataDate() const { return m_date; }   // "2026-11-17": newest registry action in the data

    // The database SDRInt uses: the user's imported copy if there is one,
    // else the built-in one. Thread safe.
    static std::shared_ptr<const AircraftDb> current();
    static void setCurrent(std::shared_ptr<const AircraftDb> db);
    // Loads <dataDir>/faa_aircraft.bin if present, else the built-in copy.
    static void loadDefault(const QString& dataDir);
    static QString importedPath(const QString& dataDir);

private:
    static constexpr int kRecordSize = 10;   // icao 3, model 3, year 1, owner 3 (little endian)
    struct Model {
        QString manufacturer, model;
        quint8 type = 0, engine = 0, engines = 0, weight = 0;
        quint16 seats = 0;
    };
    QByteArray m_records;   // sorted by ICAO address
    std::vector<Model> m_models;
    QStringList m_owners;   // index 0 = none
    QString m_date;
};

} // namespace sdrint::adsb
