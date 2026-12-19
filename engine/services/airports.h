// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Airports and military airfields for the map, from OurAirports (public
// domain, https://ourairports.com/data/). A copy is built into the program,
// so the layers work offline. "Update" in Settings downloads the current
// data on request only, and replaces the saved copy only when the download,
// the conversion and the sanity checks all succeed (atomically, so a failed
// update never removes or damages the data that is there).
//
// Format of the airports JSON (the built-in copy and an updated copy):
//   {"v":1, "source":..., "generated":"2026-11-20", "fields":[...],
//    "airports":[[code, iata, name, lat, lon, size, military, elevation_ft,
//                 [[lat1, lon1, lat2, lon2, width_ft], ...]], ...]}
//   size: 0 large, 1 medium, 2 small (small fields only when military)
#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>

class QNetworkAccessManager;
class QNetworkReply;

namespace sdrint::services {

// RFC 4180 CSV: quoted fields, "" inside quotes, line breaks inside quotes.
QList<QStringList> parseCsv(const QByteArray& data);

// Recognises military airfields by name ("Air Force Base", "Naval Air
// Station", "Army Airfield", ...) and OurAirports keywords.
bool looksMilitary(const QString& name, const QString& keywords);

struct AirportsData {
    QByteArray json;
    QString generated;     // yyyy-MM-dd
    int total = 0;
    int large = 0;         // civil
    int medium = 0;        // civil
    int military = 0;
};

// Converts OurAirports airports.csv + runways.csv. Returns false with *error.
bool buildAirports(const QByteArray& airportsCsv, const QByteArray& runwaysCsv, const QString& generated,
                   AirportsData* out, QString* error);

class AirportsStore : public QObject {
    Q_OBJECT
public:
    // savedFile: where an updated copy is kept (e.g. <data>/airports.json)
    explicit AirportsStore(const QString& savedFile, QObject* parent = nullptr);
    ~AirportsStore() override;

    const QByteArray& json() const { return m_current.json; }
    // {"source": "built-in"|"updated", "generated", "total", "large", "medium",
    //  "military", "updating", "last": {"ok", "message", "time"}}
    QJsonObject info() const;
    bool updating() const { return m_updating; }

    // Downloads and converts the current OurAirports data (asynchronous).
    // Returns false if an update is already running.
    bool startUpdate();

    static constexpr qint64 kMaxDownloadBytes = 64LL * 1024 * 1024;

signals:
    void updateFinished(bool ok, const QString& message);

private:
    bool loadFile(const QString& path, AirportsData* out) const;
    void downloadsDone();
    void finish(bool ok, const QString& message);

    QString m_savedFile;
    AirportsData m_current;
    bool m_currentIsUpdate = false;
    bool m_updating = false;
    QNetworkAccessManager* m_nam = nullptr;
    QNetworkReply* m_airportsReply = nullptr;
    QNetworkReply* m_runwaysReply = nullptr;
    int m_pending = 0;
    bool m_lastOk = false;
    QString m_lastMessage;
    QDateTime m_lastTime;
};

} // namespace sdrint::services
