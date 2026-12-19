// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "lora/meshcore.h"

#include <QDateTime>
#include <QJsonObject>
#include <QTimeZone>

#include <cmath>

namespace sdrint::lora {

namespace {
constexpr int kMaxPath = 64;
constexpr int kMaxPayload = 184;
constexpr int kAdvertFixed = 32 + 4 + 64;   // public key, timestamp, signature

quint32 le32(const char* p)
{
    return quint32(uint8_t(p[0])) | quint32(uint8_t(p[1])) << 8 | quint32(uint8_t(p[2])) << 16
           | quint32(uint8_t(p[3])) << 24;
}
void putLe32(QByteArray& b, quint32 v)
{
    for (int i = 0; i < 4; ++i)
        b.append(char((v >> (8 * i)) & 0xFF));
}
QString routeName(int r)
{
    switch (r) {
    case 0: return QStringLiteral("transport flood");
    case 1: return QStringLiteral("flood");
    case 2: return QStringLiteral("direct");
    default: return QStringLiteral("transport direct");
    }
}
} // namespace

std::optional<MeshcorePacket> parseMeshcorePacket(const QByteArray& f)
{
    if (f.size() < 2)
        return std::nullopt;
    MeshcorePacket p;
    const uint8_t h = uint8_t(f[0]);
    p.routeType = h & 0x03;
    p.payloadType = (h >> 2) & 0x0F;
    p.payloadVersion = h >> 6;
    if (p.payloadVersion != 0)
        return std::nullopt;   // only version 1 exists
    int pos = 1;
    if (p.routeType == 0 || p.routeType == 3)
        pos += 4;              // transport codes
    if (f.size() < pos + 1)
        return std::nullopt;
    const uint8_t pl = uint8_t(f[pos++]);
    p.hops = pl & 0x3F;
    p.hashSize = (pl >> 6) + 1;
    if (p.hashSize > 3)
        return std::nullopt;
    const int pathBytes = p.hops * p.hashSize;
    if (pathBytes > kMaxPath || f.size() < pos + pathBytes)
        return std::nullopt;
    p.path = f.mid(pos, pathBytes);
    pos += pathBytes;
    p.payload = f.mid(pos);
    if (p.payload.size() > kMaxPayload)
        return std::nullopt;
    return p;
}

std::optional<MeshcoreAdvert> parseMeshcoreAdvert(const QByteArray& b)
{
    if (b.size() < kAdvertFixed + 1)
        return std::nullopt;
    MeshcoreAdvert a;
    a.publicKey = b.left(32);
    a.timestamp = le32(b.constData() + 32);
    int pos = kAdvertFixed;
    const uint8_t flags = uint8_t(b[pos++]);
    a.nodeType = flags & 0x0F;
    if (a.nodeType < 1 || a.nodeType > 4)
        return std::nullopt;
    if (flags & 0x10) {
        if (b.size() < pos + 8)
            return std::nullopt;
        const double lat = qint32(le32(b.constData() + pos)) / 1e6;
        const double lon = qint32(le32(b.constData() + pos + 4)) / 1e6;
        pos += 8;
        // 0,0 means "not set" on many nodes
        if (std::abs(lat) <= 90 && std::abs(lon) <= 180 && (lat != 0 || lon != 0)) {
            a.lat = lat;
            a.lon = lon;
        }
    }
    if (flags & 0x20)
        pos += 2;
    if (flags & 0x40)
        pos += 2;
    if (pos > b.size())
        return std::nullopt;
    if (flags & 0x80) {
        QByteArray n = b.mid(pos);
        const int z = int(n.indexOf('\0'));
        if (z >= 0)
            n.truncate(z);
        a.name = QString::fromUtf8(n).trimmed();
        // keep printable text only
        QString clean;
        for (const QChar c : std::as_const(a.name))
            if (c.isPrint())
                clean += c;
        a.name = clean.left(32);
    }
    return a;
}

QString meshcoreNodeType(int type)
{
    switch (type) {
    case 1: return QStringLiteral("Companion");
    case 2: return QStringLiteral("Repeater");
    case 3: return QStringLiteral("Room server");
    case 4: return QStringLiteral("Sensor");
    default: return QStringLiteral("Node");
    }
}

QString meshcoreNodeId(const QByteArray& publicKey)
{
    return QString::fromLatin1(publicKey.left(6).toHex());
}

Event meshcoreEvent(const MeshcoreAdvert& a, const MeshcorePacket& p, const MeshcoreRadioInfo& r, qint64 tsMs)
{
    Event e;
    e.tsMs = tsMs;
    e.source = kSourceMeshcore;
    e.sourceId = meshcoreNodeId(a.publicKey);
    e.name = a.name;
    e.lat = a.lat;
    e.lon = a.lon;
    e.freqMhz = r.freqMhz;
    QStringList parts;
    parts << (a.name.isEmpty() ? e.sourceId : a.name) << meshcoreNodeType(a.nodeType);
    parts << (p.hops == 0 ? QStringLiteral("direct") : QStringLiteral("%1 hop%2").arg(p.hops).arg(p.hops == 1 ? "" : "s"));
    if (!a.lat)
        parts << QStringLiteral("no position shared");
    e.summary = parts.join(QStringLiteral(" · "));

    QJsonObject o;
    o[QStringLiteral("public_key")] = QString::fromLatin1(a.publicKey.toHex());
    o[QStringLiteral("node_type")] = meshcoreNodeType(a.nodeType);
    if (!a.name.isEmpty())
        o[QStringLiteral("name")] = a.name;
    if (a.timestamp > 0)
        o[QStringLiteral("advert_time")] =
            QDateTime::fromSecsSinceEpoch(a.timestamp).toUTC().toString(Qt::ISODate);
    o[QStringLiteral("route")] = routeName(p.routeType);
    o[QStringLiteral("hops")] = p.hops;
    if (!p.path.isEmpty())
        o[QStringLiteral("path")] = QString::fromLatin1(p.path.toHex(','));
    o[QStringLiteral("rssi_dbfs")] = std::round(r.rssiDb * 10) / 10;
    o[QStringLiteral("snr_db")] = std::round(r.snrDb * 10) / 10;
    o[QStringLiteral("freq_offset_hz")] = std::round(r.cfoHz);
    o[QStringLiteral("coding_rate")] = QStringLiteral("4/%1").arg(4 + r.codingRate);
    e.payload = o;
    return e;
}

QByteArray meshcoreTestAdvert(const QByteArray& publicKey, quint32 timestamp, int nodeType,
                              std::optional<double> lat, std::optional<double> lon, const QString& name)
{
    QByteArray b;
    b.append(char(0x01 | (kMeshcorePayloadAdvert << 2)));   // flood, advert, version 1
    b.append(char(0));                                       // no path yet
    b.append(publicKey.left(32).leftJustified(32, '\0'));
    putLe32(b, timestamp);
    b.append(QByteArray(64, '\0'));                          // signature (not checked)
    uint8_t flags = uint8_t(nodeType & 0x0F);
    if (lat && lon)
        flags |= 0x10;
    if (!name.isEmpty())
        flags |= 0x80;
    b.append(char(flags));
    if (lat && lon) {
        putLe32(b, quint32(qint32(std::lround(*lat * 1e6))));
        putLe32(b, quint32(qint32(std::lround(*lon * 1e6))));
    }
    if (!name.isEmpty())
        b.append(name.toUtf8());
    return b;
}

} // namespace sdrint::lora
