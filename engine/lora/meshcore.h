// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// MeshCore over-the-air packets (LoRa, sync word 0x12). Only node adverts are
// reported: they are sent in the clear and carry the node's name, type and,
// when the owner shares it, its position. Every other MeshCore payload is
// encrypted or carries no position, so it is counted and dropped. Layout
// follows the public MeshCore documentation (docs.meshcore.io, packet_format
// and payloads); no firmware code is copied.
#pragma once

#include "core/event.h"

#include <QByteArray>
#include <QString>
#include <optional>

namespace sdrint::lora {

inline constexpr int kMeshcoreSyncWord = 0x12;   // RadioLib "private" sync word
inline constexpr int kMeshcorePayloadAdvert = 0x04;

struct MeshcorePacket {
    int routeType = 0;        // 0 transport flood, 1 flood, 2 direct, 3 transport direct
    int payloadType = 0;      // 0x04 = advert
    int payloadVersion = 0;
    int hops = 0;             // path hashes collected so far
    int hashSize = 1;         // bytes per path hash
    QByteArray path;
    QByteArray payload;
};

// The packet layout around the payload; nullopt when the bytes cannot be a
// MeshCore packet (unknown version, path or payload too long).
std::optional<MeshcorePacket> parseMeshcorePacket(const QByteArray& frame);

struct MeshcoreAdvert {
    QByteArray publicKey;     // 32 bytes (Ed25519)
    quint32 timestamp = 0;    // the node's clock, unix seconds
    int nodeType = 0;         // 1 companion (chat), 2 repeater, 3 room server, 4 sensor
    std::optional<double> lat;
    std::optional<double> lon;
    QString name;
};

std::optional<MeshcoreAdvert> parseMeshcoreAdvert(const QByteArray& payload);
QString meshcoreNodeType(int type);   // "Companion", "Repeater", ...
QString meshcoreNodeId(const QByteArray& publicKey);   // first 6 bytes of the key, hex

struct MeshcoreRadioInfo {
    double freqMhz = 0;
    double rssiDb = 0;
    double snrDb = 0;
    double cfoHz = 0;
    int codingRate = 1;
};

Event meshcoreEvent(const MeshcoreAdvert& a, const MeshcorePacket& p, const MeshcoreRadioInfo& r, qint64 tsMs);

// Builds an advert packet as a node sends it (flood route, no path, zero
// signature). For tests and the simulator only.
QByteArray meshcoreTestAdvert(const QByteArray& publicKey, quint32 timestamp, int nodeType,
                              std::optional<double> lat, std::optional<double> lon, const QString& name);

} // namespace sdrint::lora
