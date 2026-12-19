// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// The few Meshtastic protobuf messages SDRInt reads from decrypted packets
// (Data, Position, User, Telemetry) and channel share links (ChannelSet),
// with a minimal protobuf wire-format reader/writer written for SDRInt.
// Field numbers follow the public Meshtastic protobufs (GPL-3.0); no
// generated code or library is used.
#pragma once

#include <QByteArray>
#include <QList>
#include <QString>
#include <optional>

namespace sdrint::lora {

// Meshtastic PortNum values used here
enum MeshPort : int {
    PortText = 1, PortPosition = 3, PortNodeInfo = 4, PortRouting = 5, PortAdmin = 6, PortTextCompressed = 7,
    PortWaypoint = 8, PortRangeTest = 66, PortTelemetry = 67, PortTraceroute = 70, PortNeighborInfo = 71,
    PortMapReport = 73
};
QString meshPortName(int port);   // "text", "position", ...

struct MeshData {
    int portnum = 0;
    QByteArray payload;
    bool wantResponse = false;
    quint32 dest = 0, source = 0, requestId = 0, replyId = 0;
};
// Strict parse: anything unexpected (unknown wire types, out-of-range
// fields, trailing garbage) fails, so a wrong key is recognised.
std::optional<MeshData> parseMeshData(const QByteArray& plain);

struct MeshPosition {
    std::optional<double> lat, lon;   // degrees
    std::optional<int> altitudeM;
    quint32 time = 0;                 // unix seconds (0 = unknown)
    std::optional<int> groundSpeedMs;
    std::optional<int> groundTrackDeg;
    int satsInView = 0;
    int precisionBits = 0;            // 0/32 = exact; lower = deliberately coarse
};
std::optional<MeshPosition> parseMeshPosition(const QByteArray& b);

struct MeshUser {
    QString id, longName, shortName;
    int hwModel = 0;
    int role = 0;
    bool isLicensed = false;
};
std::optional<MeshUser> parseMeshUser(const QByteArray& b);
QString meshHwModelName(int model);   // "T-Echo", ... or "model 42"

struct MeshTelemetry {
    std::optional<int> batteryLevel;   // percent (101 = powered)
    std::optional<double> voltage;
    std::optional<double> channelUtil, airUtilTx;
    std::optional<quint32> uptimeSec;
    std::optional<double> temperatureC, humidity, pressureHpa;
};
std::optional<MeshTelemetry> parseMeshTelemetry(const QByteArray& b);

// Channel share link ("https://meshtastic.org/e/#<base64url ChannelSet>") ->
// (name, psk) pairs. Empty names are returned as empty strings.
QList<QPair<QString, QByteArray>> parseMeshChannelUrl(const QString& url);

// --- writing (simulator and tests only) ---
QByteArray encodeMeshData(int portnum, const QByteArray& payload);
QByteArray encodeMeshPosition(double lat, double lon, int altitudeM, quint32 time);
QByteArray encodeMeshUser(const QString& id, const QString& longName, const QString& shortName, int hwModel);
QByteArray encodeMeshDeviceMetrics(int batteryLevel, double voltage, quint32 uptimeSec);
QByteArray encodeMeshChannelSet(const QList<QPair<QString, QByteArray>>& channels);

} // namespace sdrint::lora
