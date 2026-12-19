// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#pragma once

#include "core/event.h"

#include <QByteArray>
#include <QJsonObject>
#include <QMap>
#include <QString>
#include <QStringList>
#include <optional>

namespace sdrint::aprs {

enum class PacketType {
    Unknown,
    Position,       // plain or compressed position report
    MicE,
    Object,
    Item,
    Weather,        // positionless weather report
    Message,
    Status,
    Telemetry,
    ThirdParty,     // wrapper; the inner packet is parsed and returned instead
    Other,
};

QString packetTypeName(PacketType t);

struct Packet {
    // AX.25 level
    QString source;              // e.g. N0CALL-9
    QString destination;
    QStringList path;            // digipeaters, '*' marks a used hop
    QByteArray info;             // raw information field

    // APRS level
    PacketType type = PacketType::Unknown;
    bool messaging = false;      // '=' / '@' capable station
    std::optional<double> lat, lon;
    bool compressed = false;
    int ambiguity = 0;           // number of position digits blanked
    QChar symbolTable, symbolCode;
    std::optional<double> courseDeg;
    std::optional<double> speedKnots;
    std::optional<double> altitudeFt;
    QString timestamp;           // raw timestamp text, if any
    QString comment;

    // objects / items
    QString objectName;
    bool alive = true;

    // Mic-E
    QString micEMessage;

    // weather (keys: wind_dir_deg, wind_speed_mph, wind_gust_mph, temp_f,
    // rain_1h_in, rain_24h_in, rain_midnight_in, humidity_pct, pressure_mbar)
    QMap<QString, double> weather;

    // message
    QString addressee;
    QString messageText;
    QString messageId;
    bool isAck = false;
    bool isReject = false;

    // status
    QString status;

    // telemetry
    int telemetrySeq = -1;
    QList<double> telemetryAnalog;
    QString telemetryBits;

    QString error;               // why parsing was partial, if it was

    bool hasPosition() const { return lat.has_value() && lon.has_value(); }
    QJsonObject toJson() const;
    QString summary() const;
};

// Parse an APRS information field together with its AX.25 addresses.
// Always returns a packet; type is Unknown/Other when the content is not
// recognised (such packets are still stored).
Packet parse(const QString& source, const QString& destination, const QStringList& path,
             const QByteArray& info);

// Parse a TNC2 monitor line "SRC>DEST,PATH1,PATH2:info".
std::optional<Packet> parseTnc2(const QByteArray& line);

// Convert to the normalized event stored by SDRInt.
Event toEvent(const Packet& p, qint64 tsMs, double freqMhz);

// helpers exposed for tests
std::optional<double> parseUncompressedLat(const QByteArray& s, int* ambiguity = nullptr);
std::optional<double> parseUncompressedLon(const QByteArray& s);
int base91(const char* s, int n);

} // namespace sdrint::aprs
