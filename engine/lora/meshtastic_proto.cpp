// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "lora/meshtastic_proto.h"

#include <QUrl>
#include <cmath>
#include <cstring>
#include <functional>

namespace sdrint::lora {

namespace {

// ---------------------------------------------------------------- wire format
enum Wire { Varint = 0, Fixed64 = 1, Bytes = 2, Fixed32 = 5 };

class Reader {
public:
    explicit Reader(const QByteArray& b) : m_p(reinterpret_cast<const uint8_t*>(b.constData())), m_end(m_p + b.size()) {}
    bool atEnd() const { return m_p >= m_end; }
    // false on malformed input
    bool next(int* field, int* wire)
    {
        quint64 key;
        if (!varint(&key) || key == 0)
            return false;
        *field = int(key >> 3);
        *wire = int(key & 7);
        return *field > 0 && *field < 536870912;
    }
    bool varint(quint64* v)
    {
        quint64 r = 0;
        for (int shift = 0; shift < 64; shift += 7) {
            if (m_p >= m_end)
                return false;
            const uint8_t b = *m_p++;
            r |= quint64(b & 0x7F) << shift;
            if (!(b & 0x80)) {
                *v = r;
                return true;
            }
        }
        return false;
    }
    bool fixed32(quint32* v)
    {
        if (m_end - m_p < 4)
            return false;
        std::memcpy(v, m_p, 4);   // little endian (Windows / x86)
        m_p += 4;
        return true;
    }
    bool fixed64(quint64* v)
    {
        if (m_end - m_p < 8)
            return false;
        std::memcpy(v, m_p, 8);
        m_p += 8;
        return true;
    }
    bool bytes(QByteArray* out)
    {
        quint64 n;
        if (!varint(&n) || n > quint64(m_end - m_p))
            return false;
        *out = QByteArray(reinterpret_cast<const char*>(m_p), int(n));
        m_p += n;
        return true;
    }
    bool skip(int wire)
    {
        quint64 v;
        quint32 f;
        QByteArray b;
        switch (wire) {
        case Varint: return varint(&v);
        case Fixed64: return fixed64(&v);
        case Bytes: return bytes(&b);
        case Fixed32: return fixed32(&f);
        default: return false;   // groups (3/4) and invalid types
        }
    }

private:
    const uint8_t* m_p;
    const uint8_t* m_end;
};

// Walks all fields; the handler returns false to reject the message.
bool walk(const QByteArray& b, const std::function<bool(int field, int wire, Reader& r)>& handler)
{
    Reader r(b);
    while (!r.atEnd()) {
        int field, wire;
        if (!r.next(&field, &wire) || !handler(field, wire, r))
            return false;
    }
    return true;
}

float asFloat(quint32 bits)
{
    float f;
    std::memcpy(&f, &bits, 4);
    return f;
}

class Writer {
public:
    QByteArray out;
    void key(int field, int wire) { varint(quint64(field) << 3 | quint64(wire)); }
    void varint(quint64 v)
    {
        do {
            uint8_t b = uint8_t(v & 0x7F);
            v >>= 7;
            if (v)
                b |= 0x80;
            out.append(char(b));
        } while (v);
    }
    void u(int field, quint64 v)
    {
        key(field, Varint);
        varint(v);
    }
    void f32(int field, quint32 v)
    {
        key(field, Fixed32);
        out.append(reinterpret_cast<const char*>(&v), 4);
    }
    void flt(int field, float v)
    {
        quint32 b;
        std::memcpy(&b, &v, 4);
        f32(field, b);
    }
    void bytes(int field, const QByteArray& b)
    {
        key(field, Bytes);
        varint(quint64(b.size()));
        out.append(b);
    }
};

} // namespace

QString meshPortName(int port)
{
    switch (port) {
    case PortText: return QStringLiteral("text");
    case PortPosition: return QStringLiteral("position");
    case PortNodeInfo: return QStringLiteral("node info");
    case PortRouting: return QStringLiteral("routing");
    case PortAdmin: return QStringLiteral("admin");
    case PortTextCompressed: return QStringLiteral("text (compressed)");
    case PortWaypoint: return QStringLiteral("waypoint");
    case PortRangeTest: return QStringLiteral("range test");
    case PortTelemetry: return QStringLiteral("telemetry");
    case PortTraceroute: return QStringLiteral("traceroute");
    case PortNeighborInfo: return QStringLiteral("neighbour info");
    case PortMapReport: return QStringLiteral("map report");
    default: return QStringLiteral("port %1").arg(port);
    }
}

std::optional<MeshData> parseMeshData(const QByteArray& plain)
{
    MeshData d;
    bool havePort = false;
    const bool ok = walk(plain, [&](int field, int wire, Reader& r) {
        quint64 v;
        quint32 f;
        switch (field) {
        case 1:
            if (wire != Varint || !r.varint(&v) || v > 511)
                return false;
            d.portnum = int(v);
            havePort = true;
            return true;
        case 2: return wire == Bytes && r.bytes(&d.payload);
        case 3:
            if (wire != Varint || !r.varint(&v) || v > 1)
                return false;
            d.wantResponse = v;
            return true;
        case 4: return wire == Fixed32 && r.fixed32(&d.dest);
        case 5: return wire == Fixed32 && r.fixed32(&d.source);
        case 6: return wire == Fixed32 && r.fixed32(&d.requestId);
        case 7: return wire == Fixed32 && r.fixed32(&d.replyId);
        case 8: return wire == Fixed32 && r.fixed32(&f);
        case 9: return wire == Varint && r.varint(&v);
        case 10: return wire == Bytes && r.skip(wire);
        default: return false;   // a wrong key produces random field numbers
        }
    });
    if (!ok || !havePort || d.portnum == 0)
        return std::nullopt;
    return d;
}

std::optional<MeshPosition> parseMeshPosition(const QByteArray& b)
{
    MeshPosition p;
    const bool ok = walk(b, [&](int field, int wire, Reader& r) {
        quint64 v;
        quint32 f;
        switch (field) {
        case 1:
            if (wire != Fixed32 || !r.fixed32(&f))
                return false;
            p.lat = qint32(f) * 1e-7;
            return true;
        case 2:
            if (wire != Fixed32 || !r.fixed32(&f))
                return false;
            p.lon = qint32(f) * 1e-7;
            return true;
        case 3:
            if (wire != Varint || !r.varint(&v))
                return false;
            p.altitudeM = int(qint32(v));
            return true;
        case 4: return wire == Fixed32 && r.fixed32(&p.time);
        case 15:
            if (wire != Varint || !r.varint(&v))
                return false;
            p.groundSpeedMs = int(v);
            return true;
        case 16:
            if (wire != Varint || !r.varint(&v))
                return false;
            p.groundTrackDeg = int(v / 100000);   // 1e-5 degrees
            return true;
        case 19:
            if (wire != Varint || !r.varint(&v))
                return false;
            p.satsInView = int(v);
            return true;
        case 23:
            if (wire != Varint || !r.varint(&v))
                return false;
            p.precisionBits = int(v);
            return true;
        default: return r.skip(wire);
        }
    });
    if (!ok)
        return std::nullopt;
    // 0,0 means "no position"
    if (p.lat && p.lon && *p.lat == 0 && *p.lon == 0) {
        p.lat.reset();
        p.lon.reset();
    }
    if ((p.lat && std::abs(*p.lat) > 90) || (p.lon && std::abs(*p.lon) > 180))
        return std::nullopt;
    return p;
}

std::optional<MeshUser> parseMeshUser(const QByteArray& b)
{
    MeshUser u;
    QByteArray s;
    const bool ok = walk(b, [&](int field, int wire, Reader& r) {
        quint64 v;
        switch (field) {
        case 1:
        case 2:
        case 3:
            if (wire != Bytes || !r.bytes(&s))
                return false;
            (field == 1 ? u.id : field == 2 ? u.longName : u.shortName) = QString::fromUtf8(s);
            return true;
        case 5:
            if (wire != Varint || !r.varint(&v))
                return false;
            u.hwModel = int(v);
            return true;
        case 6:
            if (wire != Varint || !r.varint(&v))
                return false;
            u.isLicensed = v;
            return true;
        case 7:
            if (wire != Varint || !r.varint(&v))
                return false;
            u.role = int(v);
            return true;
        default: return r.skip(wire);
        }
    });
    if (!ok)
        return std::nullopt;
    return u;
}

QString meshHwModelName(int model)
{
    switch (model) {
    case 0: return QString();
    case 1: return QStringLiteral("T-LoRa V2");
    case 4: return QStringLiteral("T-Beam");
    case 7: return QStringLiteral("T-Echo");
    case 9: return QStringLiteral("RAK4631");
    case 43: return QStringLiteral("Heltec V3");
    case 44: return QStringLiteral("Heltec Wireless Stick Lite V3");
    default: return QStringLiteral("model %1").arg(model);
    }
}

std::optional<MeshTelemetry> parseMeshTelemetry(const QByteArray& b)
{
    MeshTelemetry t;
    QByteArray sub;
    const bool ok = walk(b, [&](int field, int wire, Reader& r) {
        quint32 f;
        if (field == 1)
            return wire == Fixed32 && r.fixed32(&f);
        if (field == 2 && wire == Bytes) {   // device metrics
            if (!r.bytes(&sub))
                return false;
            return walk(sub, [&](int fd, int w, Reader& rr) {
                quint64 v;
                quint32 x;
                switch (fd) {
                case 1:
                    if (w != Varint || !rr.varint(&v))
                        return false;
                    t.batteryLevel = int(v);
                    return true;
                case 2:
                case 3:
                case 4:
                    if (w != Fixed32 || !rr.fixed32(&x))
                        return false;
                    (fd == 2 ? t.voltage : fd == 3 ? t.channelUtil : t.airUtilTx) = double(asFloat(x));
                    return true;
                case 5:
                    if (w != Varint || !rr.varint(&v))
                        return false;
                    t.uptimeSec = quint32(v);
                    return true;
                default: return rr.skip(w);
                }
            });
        }
        if (field == 3 && wire == Bytes) {   // environment metrics
            if (!r.bytes(&sub))
                return false;
            return walk(sub, [&](int fd, int w, Reader& rr) {
                quint32 x;
                if (fd >= 1 && fd <= 3) {
                    if (w != Fixed32 || !rr.fixed32(&x))
                        return false;
                    (fd == 1 ? t.temperatureC : fd == 2 ? t.humidity : t.pressureHpa) = double(asFloat(x));
                    return true;
                }
                return rr.skip(w);
            });
        }
        return r.skip(wire);
    });
    if (!ok)
        return std::nullopt;
    return t;
}

QList<QPair<QString, QByteArray>> parseMeshChannelUrl(const QString& url)
{
    QList<QPair<QString, QByteArray>> out;
    QString frag = url.trimmed();
    const int hash = int(frag.indexOf(QLatin1Char('#')));
    if (hash >= 0)
        frag = frag.mid(hash + 1);
    else if (frag.contains(QLatin1Char('/')))
        return out;
    frag = QUrl::fromPercentEncoding(frag.toLatin1());
    // base64url without padding
    QByteArray b64 = frag.toLatin1();
    b64.replace('-', '+').replace('_', '/');
    while (b64.size() % 4)
        b64.append('=');
    const auto set = QByteArray::fromBase64Encoding(b64, QByteArray::AbortOnBase64DecodingErrors);
    if (!set)
        return out;
    QByteArray settings;
    walk(*set, [&](int field, int wire, Reader& r) {
        if (field == 1 && wire == Bytes) {   // ChannelSettings
            if (!r.bytes(&settings))
                return false;
            QString name;
            QByteArray psk, s;
            const bool ok = walk(settings, [&](int fd, int w, Reader& rr) {
                if (fd == 2 && w == Bytes)
                    return rr.bytes(&psk);
                if (fd == 3 && w == Bytes) {
                    if (!rr.bytes(&s))
                        return false;
                    name = QString::fromUtf8(s);
                    return true;
                }
                return rr.skip(w);
            });
            if (ok)
                out.append({name, psk});
            return ok;
        }
        return r.skip(wire);
    });
    return out;
}

QByteArray encodeMeshData(int portnum, const QByteArray& payload)
{
    Writer w;
    w.u(1, quint64(portnum));
    w.bytes(2, payload);
    return w.out;
}

QByteArray encodeMeshPosition(double lat, double lon, int altitudeM, quint32 time)
{
    Writer w;
    w.f32(1, quint32(qint32(std::llround(lat * 1e7))));
    w.f32(2, quint32(qint32(std::llround(lon * 1e7))));
    w.u(3, quint64(qint64(altitudeM)));
    w.f32(4, time);
    return w.out;
}

QByteArray encodeMeshUser(const QString& id, const QString& longName, const QString& shortName, int hwModel)
{
    Writer w;
    w.bytes(1, id.toUtf8());
    w.bytes(2, longName.toUtf8());
    w.bytes(3, shortName.toUtf8());
    w.u(5, quint64(hwModel));
    return w.out;
}

QByteArray encodeMeshDeviceMetrics(int batteryLevel, double voltage, quint32 uptimeSec)
{
    Writer m;
    m.u(1, quint64(batteryLevel));
    m.flt(2, float(voltage));
    m.u(5, uptimeSec);
    Writer w;
    w.bytes(2, m.out);
    return w.out;
}

QByteArray encodeMeshChannelSet(const QList<QPair<QString, QByteArray>>& channels)
{
    Writer set;
    for (const auto& [name, psk] : channels) {
        Writer s;
        s.bytes(2, psk);
        s.bytes(3, name.toUtf8());
        set.bytes(1, s.out);
    }
    return set.out;
}

} // namespace sdrint::lora
