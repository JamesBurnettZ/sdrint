// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Meshtastic over-the-air packet header (the unencrypted 16 bytes in front of
// every packet), modem presets, the default channel frequency, and decoding of
// the payload for channels SDRInt has the key for: the public default channel
// and channels the user adds with their own keys. Other payloads stay
// encrypted and are reported only by their size. Field layout and the
// frequency slot formula follow the public Meshtastic documentation and
// firmware (GPL-3.0); no firmware code is copied.
#pragma once

#include "core/event.h"

#include <QByteArray>
#include <QHash>
#include <QString>
#include <QStringList>
#include <optional>

namespace sdrint::lora {

struct MeshPreset {
    QString name;        // "LongFast"
    int sf = 11;
    double bandwidth = 250000;
    int cr = 1;          // 1..4 = 4/5..4/8 (informational; the header carries it)
};

const QList<MeshPreset>& meshPresets();
std::optional<MeshPreset> meshPreset(const QString& name);

// US 902-928 MHz band: centre frequency of the default (primary) channel
// for a preset, as the firmware computes it with channel_num = 0:
// slot = djb2(channel name, or the preset name when unnamed) % slots.
quint32 djb2(const QByteArray& s);
double meshDefaultFrequencyUs(const QString& presetName, const QString& channelName = {});

// Channel hash byte in the header: xor of the name bytes ^ xor of the key.
uint8_t meshChannelHash(const QString& channelName, const QByteArray& psk);
// Name of a well-known public channel matching a hash byte ("LongFast"...),
// or empty. Uses only the published default key, to label the channel.
QString meshKnownChannel(uint8_t hash);

struct MeshHeader {
    quint32 to = 0;
    quint32 from = 0;
    quint32 id = 0;
    int hopLimit = 0;
    bool wantAck = false;
    bool viaMqtt = false;
    int hopStart = 0;      // 0 for old firmware (unknown)
    uint8_t channel = 0;   // channel hash
    uint8_t nextHop = 0;   // last byte of the next hop node (0 = none)
    uint8_t relayNode = 0; // last byte of the node that relayed it (0 = none)
    int encryptedBytes = 0;

    bool broadcast() const { return to == 0xFFFFFFFFu; }
    int hopsAway() const { return hopStart > 0 && hopStart >= hopLimit ? hopStart - hopLimit : -1; }
};

std::optional<MeshHeader> parseMeshHeader(const QByteArray& frame);
QString meshNodeId(quint32 n);   // "!a1b2c3d4"

struct MeshRadioInfo {
    double freqMhz = 0;
    QString preset;
    double rssiDb = 0;   // dBFS
    double snrDb = 0;
    double cfoHz = 0;
    int codingRate = 1;
    int correctedCodewords = 0;
};

Event meshEvent(const MeshHeader& h, const MeshRadioInfo& r, qint64 tsMs);

// Tries the channel keys whose hash matches the header's channel byte (only
// keys SDRInt was given: the public default key and the user's own). On
// success the event gets the decoded content: position (lat/lon), node names,
// telemetry, text. names caches node long names (node id -> name) so later
// packets of a node carry its name. Returns the decoded port, or 0.
struct MeshChannelKey;
int meshDecodeInto(Event& e, const MeshHeader& h, const QByteArray& encrypted,
                   const QList<MeshChannelKey>& channels, QHash<quint32, QString>* names);

} // namespace sdrint::lora
