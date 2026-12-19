// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "decode/packet_kind.h"

#include "aprs/aprs_parser.h"

#include <QRegularExpression>
#include <algorithm>

namespace sdrint::decode {

namespace {
QString readable(const QByteArray& b)
{
    const auto odd = std::count_if(b.begin(), b.end(), [](char c) { const auto u = uint8_t(c); return u < 9 || (u > 13 && u < 32) || u > 126; });
    if (odd * 5 > b.size())
        return QStringLiteral("%1 bytes: %2%3").arg(b.size()).arg(QString::fromLatin1(b.left(32).toHex(' ')), b.size() > 32 ? QStringLiteral(" …") : QString());
    return QString::fromLatin1(b).simplified();
}

QString ip(const QByteArray& b, int at)
{
    return QStringLiteral("%1.%2.%3.%4").arg(uint8_t(b[at])).arg(uint8_t(b[at + 1])).arg(uint8_t(b[at + 2])).arg(uint8_t(b[at + 3]));
}

// Content without a protocol number: is it APRS?
bool isAprs(const aprs::Packet& p, const QString& dest)
{
    static const QRegularExpression aprsDest(QStringLiteral("^(AP|GPS|WX|SPC|SYM|TEL|AIR|ALLTON|DGPS|DRILL|SKYWRN|ZIP|RELAY|WIDE|TRACE)"));
    using T = aprs::PacketType;
    switch (p.type) {
    case T::Position: case T::Object: case T::Item: return p.hasPosition();
    case T::MicE: return p.hasPosition();
    case T::Message: return !p.addressee.isEmpty();
    case T::Telemetry: case T::Weather: return true;
    default: break;
    }
    return aprsDest.match(dest).hasMatch() || p.info.startsWith("$ULTW") || p.info.startsWith("$GP");
}

QString aprsType(const aprs::Packet& p)
{
    using T = aprs::PacketType;
    if (!p.weather.isEmpty() || p.type == T::Weather || p.info.startsWith("$ULTW"))
        return QStringLiteral("Weather");
    switch (p.type) {
    case T::Position: return p.symbolCode == QLatin1Char('#') || p.symbolCode == QLatin1Char('&') ? QStringLiteral("Digipeater/gateway") : QStringLiteral("Position");
    case T::MicE: return QStringLiteral("Position (Mic-E)");
    case T::Object: return QStringLiteral("Object");
    case T::Item: return QStringLiteral("Item");
    case T::Message: return p.isAck || p.isReject ? QStringLiteral("Message reply") : p.addressee.startsWith(QLatin1String("BLN")) ? QStringLiteral("Bulletin") : QStringLiteral("Message");
    case T::Status: return QStringLiteral("Status");
    case T::Telemetry: return QStringLiteral("Telemetry");
    default: break;
    }
    return p.info.startsWith("$GP") ? QStringLiteral("GPS") : QStringLiteral("Other");
}
} // namespace

PacketKind packetKind(const aprs::Ax25Frame& f, qint64 nowMs, double freqMhz)
{
    const QString dest = f.dest.call.toUpper();
    const uint8_t c = f.control, u = c & 0xEF;
    const QByteArray& d = f.info;
    PacketKind k{QStringLiteral("Packet"), {}, {}, {}};

    // keeping a connection up: no content
    if ((c & 3) == 1) {
        static const char* names[] = {"received OK", "busy, wait", "please resend", "please resend one"};
        k.type = QString::fromLatin1(names[(c >> 2) & 3]);
        return k;
    }
    if ((c & 3) == 3 && u != 0x03) {
        k.type = u == 0x2F || u == 0x6F ? QStringLiteral("connect request") : u == 0x43 ? QStringLiteral("disconnect request")
               : u == 0x63 ? QStringLiteral("accepted") : u == 0x0F ? QStringLiteral("not connected") : u == 0x87 ? QStringLiteral("protocol error")
               : u == 0xAF ? QStringLiteral("capabilities") : u == 0xE3 ? QStringLiteral("link test") : QStringLiteral("control");
        return k;
    }

    switch (f.pid) {
    case 0xCF:
        k.protocol = QStringLiteral("NET/ROM");
        if (dest == QLatin1String("NODES") && d.startsWith('\xFF')) {
            k.type = QStringLiteral("Routing broadcast");
            k.text = QStringLiteral("node %1, %2 routes").arg(QString::fromLatin1(d.mid(1, 6)).trimmed()).arg(std::max<qsizetype>(0, d.size() - 7) / 21);
        } else {
            k.type = QStringLiteral("Node traffic");
            k.text = readable(d);
        }
        return k;
    case 0xCC: case 0x06: case 0x07:
        k.protocol = QStringLiteral("TCP/IP");
        if (f.pid == 0xCC && d.size() >= 20 && (uint8_t(d[0]) >> 4) == 4) {
            const int proto = uint8_t(d[9]);
            k.type = proto == 1 ? QStringLiteral("ICMP") : proto == 6 ? QStringLiteral("TCP") : proto == 17 ? QStringLiteral("UDP") : QStringLiteral("IP protocol %1").arg(proto);
            const int at = (uint8_t(d[0]) & 15) * 4;
            const auto port = [&](int o) { return (proto == 6 || proto == 17) && at >= 20 && d.size() >= at + 4 ? QStringLiteral(":%1").arg((uint8_t(d[at + o]) << 8) | uint8_t(d[at + o + 1])) : QString(); };
            k.text = QStringLiteral("%1%2 to %3%4, %5 bytes").arg(ip(d, 12), port(0), ip(d, 16), port(2)).arg(d.size());
        } else {
            k.type = QStringLiteral("compressed");
            k.text = QStringLiteral("%1 bytes").arg(d.size());
        }
        return k;
    case 0xCD: k.protocol = QStringLiteral("TCP/IP"); k.type = QStringLiteral("ARP"); k.text = readable(d); return k;
    case 0xCE: k.protocol = QStringLiteral("FlexNet"); k.text = readable(d); return k;
    case 0x01: k.protocol = QStringLiteral("ROSE"); k.text = readable(d); return k;
    case 0xC3: k.protocol = QStringLiteral("TexNet"); k.text = readable(d); return k;
    case 0xCA: case 0xCB: k.protocol = QStringLiteral("AppleTalk"); k.text = readable(d); return k;
    case 0x08: k.type = QStringLiteral("part of a long message"); k.text = readable(d); return k;
    default: break;
    }

    const bool ui = u == 0x03;
    if (ui && f.pid == 0xF0) {
        const aprs::Packet p = aprs::parse(f.source(), f.destination(), f.path(), d);
        if (isAprs(p, dest)) {
            k.protocol = QStringLiteral("APRS");
            k.type = aprsType(p);
            k.event = aprs::toEvent(p, nowMs, freqMhz);
            k.text = p.type == aprs::PacketType::Other || p.type == aprs::PacketType::Unknown ? readable(d) : p.summary();
            return k;
        }
    }

    k.text = readable(d);
    static const QRegularExpression winlink(QStringLiteral("winlink|wl2k|\\bRMS\\b"), QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression bbs(QStringLiteral("^\\[[A-Za-z0-9]+-[^\\]]+\\$?\\]|\\bBBS\\b|mailbox"), QRegularExpression::CaseInsensitiveOption);
    const bool text = !k.text.contains(QLatin1String(" bytes: "));
    if (text && winlink.match(k.text).hasMatch())
        k.protocol = QStringLiteral("Winlink");
    else if (text && (bbs.match(k.text).hasMatch() || dest == QLatin1String("MAIL") || dest == QLatin1String("FBB")))
        k.protocol = QStringLiteral("BBS");
    if (!ui)
        k.type = text ? QStringLiteral("session text") : QStringLiteral("session data");
    else if (dest == QLatin1String("MAIL"))
        k.type = QStringLiteral("mail waiting");
    else if (dest == QLatin1String("ID") || dest == QLatin1String("CWID"))
        k.type = QStringLiteral("station ID");
    else if (dest == QLatin1String("CQ"))
        k.type = QStringLiteral("calling anyone");
    else
        k.type = text ? QStringLiteral("beacon") : QStringLiteral("data");
    return k;
}

} // namespace sdrint::decode
