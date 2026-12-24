// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#pragma once

#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QMetaType>
#include <QString>
#include <optional>

namespace sdrint {

// Seconds without an update after which a row leaves the tables, per source
// (missing or 0 = never).
using StaleTimeouts = QHash<QString, int>;

// Source identifiers used in the database and across the app.
inline const QString kSourceAprs = QStringLiteral("aprs");
inline const QString kSourceAdsb = QStringLiteral("adsb");
inline const QString kSourceMesh = QStringLiteral("mesh");  // Meshtastic LoRa packets
inline const QString kSourceMeshcore = QStringLiteral("meshcore"); // MeshCore LoRa node adverts
inline const QString kSourceIsm = QStringLiteral("ism");    // sensors and remotes on 433.92 MHz
// Receivers whose events are aircraft (source adsb, payload.receiver says which)
inline const QString kSourceUat = QStringLiteral("uat");    // 978 MHz UAT
inline const QString kSourceVdl2 = QStringLiteral("vdl2");  // VDL Mode 2 (ACARS) on 136 MHz

inline const QString kSourceRadio = QStringLiteral("radio"); // calls, messages and positions heard on signal tabs
inline const QString kSourceVoice = QStringLiteral("voice"); // analog voice: somebody talked on a frequency listened to

// The source a receiver's events are stored under: adsb for UAT and VDL2,
// else the receiver's own.
QString eventSourceOf(const QString& receiver);
// The receiver an event came from (payload.receiver if it says, else its source).
QString receiverOf(const struct Event& e);
// Is it worth a contact? A position, weather, a sensor reading, a message,
// somebody who talked, a station that says who it is: yes. Packets that only
// say a packet was sent (encrypted, routing, telemetry without values): no;
// they are kept as packets all the same.
bool isContact(const struct Event& e);

// Every receiver, in display order.
const QStringList& allSourceIds();
// Every source with events: the receivers and kSourceRadio.
const QStringList& eventSourceIds();
// The EventFilter bit of a source (0 if unknown).
int sourceBit(const QString& source);

// One normalized event produced by any collector.
struct Event {
    qint64 id = 0;                    // database row id (0 until stored)
    qint64 tsMs = 0;                  // UTC milliseconds since the epoch
    QString source;                   // "aprs" or "adsb"
    QString sourceId;                 // callsign / object name or ICAO hex
    QString name;                     // display name (callsign, object name); may be empty
    std::optional<double> lat;
    std::optional<double> lon;
    std::optional<double> altitudeM;
    std::optional<double> speedKmh;
    std::optional<double> headingDeg;
    double freqMhz = 0.0;
    QString summary;                  // short human text
    QJsonObject payload;              // full decoded packet

    bool hasPosition() const { return lat.has_value() && lon.has_value(); }
};

// Latest known state of one station / aircraft.
struct EntityState {
    QString source;
    QString sourceId;
    QString name;
    std::optional<double> lat;
    std::optional<double> lon;
    std::optional<double> altitudeM;
    std::optional<double> speedKmh;
    std::optional<double> headingDeg;
    qint64 firstSeenMs = 0;
    qint64 lastSeenMs = 0;
    qint64 eventCount = 0;
    QString lastSummary;
    // An APRS station's latest weather report (payload.weather: temp_f,
    // wind_speed_mph, rain_1h_in, ...) and its time; empty if it never sent one.
    QJsonObject weather;
    qint64 weatherMs = 0;
    double freqMhz = 0;   // of the latest position (radio and APRS only)
};

// Filter used by the Live Feed (both the SQL query and live incoming rows).
struct EventFilter {
    enum Sources { Aprs = 1, Adsb = 2, Both = 3, Mesh = 4, Meshcore = 8, Radio = 16, Ism = 32, Voice = 64, All = 127 };
    int sources = All;
    QString text;             // case-insensitive match on source_id or summary
    qint64 windowMs = 0;      // 0 = all time, else only events newer than now - windowMs
    qint64 sinceMs = 0;       // 0 = no limit, else only events after this time (Live Feed "Clear")
    bool onlyWithPosition = false;
    QString station, stationSource;   // only what this one sent; empty: everybody's
    int limit = 5000;

    bool matches(const Event& e, qint64 nowMs) const;
};

QString isoUtc(qint64 ms);          // 2026-11-18T12:34:56.789Z
qint64 parseIsoUtc(const QString& s);
qint64 nowUtcMs();

} // namespace sdrint

Q_DECLARE_METATYPE(sdrint::Event)
Q_DECLARE_METATYPE(sdrint::EntityState)
Q_DECLARE_METATYPE(sdrint::EventFilter)
