// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "lora/meshtastic.h"

#include "lora/meshtastic_crypto.h"
#include "lora/meshtastic_proto.h"

#include <QJsonObject>
#include <cmath>

namespace sdrint::lora {

namespace {
quint32 le32(const QByteArray& b, int at)
{
    return quint32(uint8_t(b[at])) | (quint32(uint8_t(b[at + 1])) << 8) | (quint32(uint8_t(b[at + 2])) << 16)
           | (quint32(uint8_t(b[at + 3])) << 24);
}

// The published default channel key ("AQ==" expanded); used only to compute
// the channel hash byte so the public default channels can be labelled.
const QByteArray& defaultKey()
{
    static const QByteArray k = QByteArray::fromHex("d4f1bb3a20290759f0bcffabcf4e6901");
    return k;
}
} // namespace

const QList<MeshPreset>& meshPresets()
{
    static const QList<MeshPreset> p{
        {QStringLiteral("LongFast"), 11, 250000, 1},
        {QStringLiteral("LongModerate"), 11, 125000, 4},
        {QStringLiteral("LongSlow"), 12, 125000, 4},
        {QStringLiteral("MediumFast"), 9, 250000, 1},
        {QStringLiteral("MediumSlow"), 10, 250000, 1},
        {QStringLiteral("ShortFast"), 7, 250000, 1},
        {QStringLiteral("ShortSlow"), 8, 250000, 1},
        {QStringLiteral("ShortTurbo"), 7, 500000, 1},
    };
    return p;
}

std::optional<MeshPreset> meshPreset(const QString& name)
{
    for (const MeshPreset& p : meshPresets())
        if (p.name.compare(name, Qt::CaseInsensitive) == 0)
            return p;
    return std::nullopt;
}

quint32 djb2(const QByteArray& s)
{
    quint32 h = 5381;
    for (char c : s)
        h = (h << 5) + h + quint32(uint8_t(c));
    return h;
}

double meshDefaultFrequencyUs(const QString& presetName, const QString& channelName)
{
    const auto p = meshPreset(presetName);
    const double bw = p ? p->bandwidth : 250000;
    const double start = 902.0e6, end = 928.0e6;
    const int numSlots = int(std::floor((end - start) / bw));
    const QByteArray key = (channelName.isEmpty() ? (p ? p->name : presetName) : channelName).toUtf8();
    const int slot = int(djb2(key) % quint32(numSlots));
    return start + bw / 2 + slot * bw;
}

uint8_t meshChannelHash(const QString& channelName, const QByteArray& psk)
{
    uint8_t h = 0;
    for (char c : channelName.toUtf8())
        h ^= uint8_t(c);
    for (char c : psk)
        h ^= uint8_t(c);
    return h;
}

QString meshKnownChannel(uint8_t hash)
{
    static const QList<QPair<uint8_t, QString>> known = [] {
        QList<QPair<uint8_t, QString>> k;
        for (const MeshPreset& p : meshPresets())
            k.append({meshChannelHash(p.name, defaultKey()), p.name});
        return k;
    }();
    for (const auto& k : known)
        if (k.first == hash)
            return k.second;
    return {};
}

std::optional<MeshHeader> parseMeshHeader(const QByteArray& f)
{
    if (f.size() < 16)
        return std::nullopt;
    MeshHeader h;
    h.to = le32(f, 0);
    h.from = le32(f, 4);
    h.id = le32(f, 8);
    const uint8_t flags = uint8_t(f[12]);
    h.hopLimit = flags & 0x07;
    h.wantAck = flags & 0x08;
    h.viaMqtt = flags & 0x10;
    h.hopStart = (flags >> 5) & 0x07;
    h.channel = uint8_t(f[13]);
    h.nextHop = uint8_t(f[14]);
    h.relayNode = uint8_t(f[15]);
    h.encryptedBytes = int(f.size()) - 16;
    // sanity: a node never sends from the broadcast or the null address
    if (h.from == 0 || h.from == 0xFFFFFFFFu)
        return std::nullopt;
    return h;
}

QString meshNodeId(quint32 n) { return QStringLiteral("!%1").arg(n, 8, 16, QLatin1Char('0')); }

Event meshEvent(const MeshHeader& h, const MeshRadioInfo& r, qint64 tsMs)
{
    Event e;
    e.tsMs = tsMs;
    e.source = kSourceMesh;
    e.sourceId = meshNodeId(h.from);
    e.freqMhz = r.freqMhz;
    const QString to = h.broadcast() ? QStringLiteral("broadcast") : meshNodeId(h.to);
    const QString chanName = meshKnownChannel(h.channel);
    const QString chan = chanName.isEmpty() ? QStringLiteral("0x%1").arg(h.channel, 2, 16, QLatin1Char('0'))
                                            : chanName;
    QStringList parts{QStringLiteral("→ %1").arg(to)};
    if (h.hopsAway() >= 0)
        parts << (h.hopsAway() == 0 ? QStringLiteral("direct") : QStringLiteral("%1 hop%2").arg(h.hopsAway()).arg(h.hopsAway() == 1 ? "" : "s"));
    parts << QStringLiteral("ch %1").arg(chan) << QStringLiteral("%1 B encrypted").arg(h.encryptedBytes);
    if (h.wantAck)
        parts << QStringLiteral("ack requested");
    if (h.viaMqtt)
        parts << QStringLiteral("via MQTT");
    e.summary = parts.join(QStringLiteral(" · "));

    QJsonObject o;
    o[QStringLiteral("from")] = meshNodeId(h.from);
    o[QStringLiteral("to")] = to;
    o[QStringLiteral("packet_id")] = QStringLiteral("0x%1").arg(h.id, 8, 16, QLatin1Char('0'));
    o[QStringLiteral("hop_limit")] = h.hopLimit;
    o[QStringLiteral("hop_start")] = h.hopStart;
    if (h.hopsAway() >= 0)
        o[QStringLiteral("hops_away")] = h.hopsAway();
    o[QStringLiteral("want_ack")] = h.wantAck;
    o[QStringLiteral("via_mqtt")] = h.viaMqtt;
    o[QStringLiteral("channel_hash")] = QStringLiteral("0x%1").arg(h.channel, 2, 16, QLatin1Char('0'));
    if (!chanName.isEmpty())
        o[QStringLiteral("channel")] = chanName;
    if (h.nextHop)
        o[QStringLiteral("next_hop")] = QStringLiteral("0x%1").arg(h.nextHop, 2, 16, QLatin1Char('0'));
    if (h.relayNode)
        o[QStringLiteral("relay_node")] = QStringLiteral("0x%1").arg(h.relayNode, 2, 16, QLatin1Char('0'));
    o[QStringLiteral("encrypted_bytes")] = h.encryptedBytes;
    o[QStringLiteral("preset")] = r.preset;
    o[QStringLiteral("rssi_dbfs")] = std::round(r.rssiDb * 10) / 10;
    o[QStringLiteral("snr_db")] = std::round(r.snrDb * 10) / 10;
    o[QStringLiteral("freq_offset_hz")] = std::round(r.cfoHz);
    o[QStringLiteral("coding_rate")] = QStringLiteral("4/%1").arg(4 + r.codingRate);
    o[QStringLiteral("fec_corrections")] = r.correctedCodewords;
    e.payload = o;
    return e;
}

int meshDecodeInto(Event& e, const MeshHeader& h, const QByteArray& encrypted, const QList<MeshChannelKey>& channels,
                   QHash<quint32, QString>* names)
{
    for (const MeshChannelKey& ch : channels) {
        if (ch.hash() != h.channel)
            continue;
        const QByteArray key = ch.aesKey();
        const QByteArray plain = key.isEmpty() ? encrypted : meshCrypt(key, h.from, h.id, encrypted);
        const auto d = parseMeshData(plain);
        if (!d)
            continue;   // another channel with the same hash byte, or not ours

        QJsonObject p = e.payload;
        p[QStringLiteral("decrypted")] = true;
        p[QStringLiteral("channel")] = ch.name;
        p[QStringLiteral("port")] = meshPortName(d->portnum);
        QString content;
        switch (d->portnum) {
        case PortPosition:
            if (const auto pos = parseMeshPosition(d->payload)) {
                if (pos->lat && pos->lon) {
                    e.lat = *pos->lat;
                    e.lon = *pos->lon;
                    p[QStringLiteral("lat")] = *pos->lat;
                    p[QStringLiteral("lon")] = *pos->lon;
                    content = QStringLiteral("position %1, %2").arg(*pos->lat, 0, 'f', 4).arg(*pos->lon, 0, 'f', 4);
                } else {
                    content = QStringLiteral("position (none)");
                }
                if (pos->altitudeM) {
                    e.altitudeM = *pos->altitudeM;
                    p[QStringLiteral("altitude_m")] = *pos->altitudeM;
                }
                if (pos->groundSpeedMs)
                    e.speedKmh = *pos->groundSpeedMs * 3.6;
                if (pos->groundTrackDeg)
                    e.headingDeg = *pos->groundTrackDeg;
                if (pos->satsInView)
                    p[QStringLiteral("sats_in_view")] = pos->satsInView;
                if (pos->precisionBits > 0 && pos->precisionBits < 32)
                    p[QStringLiteral("position_precision_bits")] = pos->precisionBits;   // shared coarsely on purpose
            }
            break;
        case PortNodeInfo:
            if (const auto u = parseMeshUser(d->payload)) {
                p[QStringLiteral("long_name")] = u->longName;
                p[QStringLiteral("short_name")] = u->shortName;
                if (const QString hw = meshHwModelName(u->hwModel); !hw.isEmpty())
                    p[QStringLiteral("hw_model")] = hw;
                if (names && !u->longName.isEmpty())
                    names->insert(h.from, u->longName);
                content = QStringLiteral("node info: %1 (%2)").arg(u->longName, u->shortName);
            }
            break;
        case PortTelemetry:
            if (const auto t = parseMeshTelemetry(d->payload)) {
                QStringList parts;
                if (t->batteryLevel) {
                    p[QStringLiteral("battery_level")] = *t->batteryLevel;
                    parts << (*t->batteryLevel > 100 ? QStringLiteral("powered") : QStringLiteral("battery %1 %").arg(*t->batteryLevel));
                }
                if (t->voltage) {
                    p[QStringLiteral("voltage")] = std::round(*t->voltage * 100) / 100;
                    parts << QStringLiteral("%1 V").arg(*t->voltage, 0, 'f', 2);
                }
                if (t->channelUtil)
                    p[QStringLiteral("channel_utilization")] = std::round(*t->channelUtil * 10) / 10;
                if (t->airUtilTx)
                    p[QStringLiteral("air_util_tx")] = std::round(*t->airUtilTx * 10) / 10;
                if (t->uptimeSec)
                    p[QStringLiteral("uptime_s")] = double(*t->uptimeSec);
                if (t->temperatureC) {
                    p[QStringLiteral("temperature_C")] = std::round(*t->temperatureC * 10) / 10;
                    parts << QStringLiteral("%1 °C").arg(*t->temperatureC, 0, 'f', 1);
                }
                if (t->humidity) {
                    p[QStringLiteral("humidity")] = std::round(*t->humidity);
                    parts << QStringLiteral("%1 %").arg(*t->humidity, 0, 'f', 0);
                }
                if (t->pressureHpa)
                    p[QStringLiteral("pressure_hpa")] = std::round(*t->pressureHpa * 10) / 10;
                content = QStringLiteral("telemetry") + (parts.isEmpty() ? QString() : QStringLiteral(": ") + parts.join(QStringLiteral(", ")));
            }
            break;
        case PortText: {
            const QString text = QString::fromUtf8(d->payload);
            p[QStringLiteral("text")] = text;
            content = QStringLiteral("\"%1\"").arg(text);
            break;
        }
        default:
            content = meshPortName(d->portnum);
            break;
        }
        if (names && names->contains(h.from)) {
            e.name = names->value(h.from);
            p[QStringLiteral("name")] = e.name;
        }
        e.payload = p;
        // summary: who, what, then the header facts
        e.summary.replace(QStringLiteral(" B encrypted"), QStringLiteral(" B"));
        const QString who = e.name.isEmpty() ? QString() : e.name + QStringLiteral(": ");
        e.summary = who + content + QStringLiteral(" · ") + e.summary;
        return d->portnum;
    }
    return 0;
}

} // namespace sdrint::lora
