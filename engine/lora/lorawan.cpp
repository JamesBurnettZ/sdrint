// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "lora/lorawan.h"

#include <QJsonObject>
#include <QStringList>
#include <algorithm>
#include <cmath>

namespace sdrint::lora {

namespace {
quint32 le32(const QByteArray& b, int at)
{
    return quint32(uint8_t(b[at])) | quint32(uint8_t(b[at + 1])) << 8 | quint32(uint8_t(b[at + 2])) << 16
           | quint32(uint8_t(b[at + 3])) << 24;
}
quint16 le16(const QByteArray& b, int at) { return quint16(uint8_t(b[at]) | uint8_t(b[at + 1]) << 8); }
QByteArray reversed(const QByteArray& b)
{
    QByteArray r(b.size(), '\0');
    std::reverse_copy(b.begin(), b.end(), r.begin());
    return r;
}
QString hex32(quint32 v) { return QStringLiteral("%1").arg(v, 8, 16, QLatin1Char('0')).toUpper(); }
QString syncText(int s) { return QStringLiteral("0x") + QString::number(s, 16).toUpper().rightJustified(2, QLatin1Char('0')); }
} // namespace

std::optional<LorawanFrame> parseLorawan(const QByteArray& b)
{
    if (b.size() < 5)
        return std::nullopt;
    const uint8_t mhdr = uint8_t(b[0]);
    if ((mhdr & 0x03) != 0 || (mhdr & 0x1C) != 0)
        return std::nullopt;   // major version 0 (LoRaWAN R1); the RFU bits are 0
    LorawanFrame f;
    f.type = LorawanFrame::Type(mhdr >> 5);
    switch (f.type) {
    case LorawanFrame::JoinRequest:
        if (b.size() != 23)
            return std::nullopt;
        f.joinEui = reversed(b.mid(1, 8));
        f.devEui = reversed(b.mid(9, 8));
        f.devNonce = le16(b, 17);
        return f;
    case LorawanFrame::JoinAccept:   // encrypted as a whole
        if (b.size() != 17 && b.size() != 33)
            return std::nullopt;
        return f;
    case LorawanFrame::RejoinRequest:
        if (b.size() != 19 && b.size() != 24)
            return std::nullopt;
        return f;
    case LorawanFrame::Proprietary:
        return std::nullopt;   // anything at all: not telling
    default:
        break;
    }
    // data: MHDR, DevAddr(4) FCtrl(1) FCnt(2) FOpts(0..15) [FPort FRMPayload] MIC(4)
    if (b.size() < 12)
        return std::nullopt;
    f.devAddr = le32(b, 1);
    const uint8_t fctrl = uint8_t(b[5]);
    f.adr = fctrl & 0x80;
    f.ack = fctrl & 0x20;
    f.foptsLength = fctrl & 0x0F;
    f.fcnt = le16(b, 6);
    const int at = 8 + f.foptsLength, end = int(b.size()) - 4;
    if (at > end)
        return std::nullopt;
    if (at < end) {
        f.fport = uint8_t(b[at]);
        f.payloadLength = end - at - 1;
        if (f.fport == 0 && f.foptsLength > 0)
            return std::nullopt;   // MAC commands either in FOpts or on port 0, never both
        if (f.fport > 224)
            return std::nullopt;   // 225..255 are reserved
    }
    return f;
}

QString lorawanTypeName(LorawanFrame::Type t)
{
    switch (t) {
    case LorawanFrame::JoinRequest: return QStringLiteral("Join request");
    case LorawanFrame::JoinAccept: return QStringLiteral("Join accept");
    case LorawanFrame::UnconfirmedUp: return QStringLiteral("Uplink");
    case LorawanFrame::UnconfirmedDown: return QStringLiteral("Downlink");
    case LorawanFrame::ConfirmedUp: return QStringLiteral("Confirmed uplink");
    case LorawanFrame::ConfirmedDown: return QStringLiteral("Confirmed downlink");
    case LorawanFrame::RejoinRequest: return QStringLiteral("Rejoin request");
    case LorawanFrame::Proprietary: return QStringLiteral("Proprietary");
    }
    return {};
}

QString euiText(const QByteArray& eui)
{
    QStringList parts;
    for (char c : eui)
        parts << QStringLiteral("%1").arg(uint8_t(c), 2, 16, QLatin1Char('0')).toUpper();
    return parts.join(QLatin1Char('-'));
}

QString lorawanNetworkOf(quint32 devAddr)
{
    // NetID 0x000013, type 0: DevAddr 0x26000000/7
    if ((devAddr >> 25) == 0x13)
        return QStringLiteral("The Things Network");
    return {};
}

void addLoraRadio(Event& e, const LoraRadioInfo& r)
{
    e.freqMhz = r.freqHz / 1e6;
    e.payload.insert(QStringLiteral("receiver"), QStringLiteral("lora"));
    e.payload.insert(QStringLiteral("sf"), r.sf);
    e.payload.insert(QStringLiteral("bandwidth_khz"), r.bandwidth / 1e3);
    e.payload.insert(QStringLiteral("rssi_db"), std::round(r.rssiDb * 10) / 10);
    e.payload.insert(QStringLiteral("snr_db"), std::round(r.snrDb * 10) / 10);
    e.payload.insert(QStringLiteral("cfo_hz"), std::round(r.cfoHz));
    if (r.syncWord >= 0)
        e.payload.insert(QStringLiteral("sync_word"), syncText(r.syncWord));
}

Event lorawanEvent(const LorawanFrame& f, const LoraRadioInfo& r, qint64 tsMs)
{
    Event e;
    e.tsMs = tsMs;
    e.source = kSourceRadio;
    QJsonObject p{{QStringLiteral("protocol"), QStringLiteral("LoRaWAN")}, {QStringLiteral("kind"), QStringLiteral("lorawan")},
                  {QStringLiteral("type"), lorawanTypeName(f.type)}, {QStringLiteral("network"), QStringLiteral("LoRaWAN")}};
    QString what;
    if (f.type == LorawanFrame::JoinRequest) {
        e.sourceId = QStringLiteral("LoRaWAN %1").arg(euiText(f.devEui));
        p.insert(QStringLiteral("dev_eui"), euiText(f.devEui));
        p.insert(QStringLiteral("join_eui"), euiText(f.joinEui));
        p.insert(QStringLiteral("dev_nonce"), int(f.devNonce));
        what = QStringLiteral("Join request · DevEUI %1 · JoinEUI %2").arg(euiText(f.devEui), euiText(f.joinEui));
    } else if (f.data()) {
        const QString addr = hex32(f.devAddr);
        e.sourceId = QStringLiteral("LoRaWAN %1").arg(addr);
        p.insert(QStringLiteral("dev_addr"), addr);
        p.insert(QStringLiteral("fcnt"), int(f.fcnt));
        if (f.fport >= 0)
            p.insert(QStringLiteral("fport"), f.fport);
        p.insert(QStringLiteral("payload_bytes"), f.payloadLength);
        const QString net = lorawanNetworkOf(f.devAddr);
        if (!net.isEmpty())
            p.insert(QStringLiteral("operator"), net);
        what = QStringLiteral("%1 · %2 · count %3%4 · %5 bytes, encrypted%6")
                   .arg(lorawanTypeName(f.type), addr)
                   .arg(f.fcnt)
                   .arg(f.fport >= 0 ? QStringLiteral(" · port %1").arg(f.fport) : QString())
                   .arg(f.payloadLength)
                   .arg(net.isEmpty() ? QString() : QStringLiteral(" · ") + net);
    } else {
        // a join accept or rejoin says nothing about who: one entry for them on this channel
        e.sourceId = QStringLiteral("LoRaWAN %1 MHz").arg(r.freqHz / 1e6, 0, 'f', 4);
        what = lorawanTypeName(f.type);
    }
    e.name = e.sourceId;
    e.summary = what;
    p.insert(QStringLiteral("text"), what);
    e.payload = p;
    addLoraRadio(e, r);
    return e;
}

Event loraRawEvent(const QByteArray& payload, const LoraRadioInfo& r, qint64 tsMs)
{
    Event e;
    e.tsMs = tsMs;
    e.source = kSourceRadio;
    int printable = 0;
    for (char c : payload)
        printable += (uint8_t(c) >= 0x20 && uint8_t(c) < 0x7F) || c == '\n' || c == '\r' || c == '\t';
    const bool text = !payload.isEmpty() && printable >= payload.size() * 9 / 10;
    const QString sync = r.syncWord >= 0 ? QStringLiteral(" sync ") + syncText(r.syncWord) : QString();
    e.sourceId = QStringLiteral("LoRa %1 SF%2/%3%4").arg(r.freqHz / 1e6, 0, 'f', 4).arg(r.sf).arg(r.bandwidth / 1e3).arg(sync);
    e.name = e.sourceId;
    const QString body = text ? QString::fromLatin1(payload).simplified() : QString::fromLatin1(payload.left(48).toHex(' ').toUpper());
    e.summary = text ? QStringLiteral("Text: %1").arg(body) : QStringLiteral("%1 bytes: %2%3").arg(payload.size()).arg(body, payload.size() > 48 ? QStringLiteral(" …") : QString());
    e.payload = {{QStringLiteral("protocol"), QStringLiteral("LoRa")}, {QStringLiteral("kind"), QStringLiteral("lora")},
                 {QStringLiteral("network"), QStringLiteral("LoRa")}, {QStringLiteral("bytes"), int(payload.size())},
                 {QStringLiteral("hex"), QString::fromLatin1(payload.toHex())}, {QStringLiteral("text"), e.summary}};
    addLoraRadio(e, r);
    return e;
}

} // namespace sdrint::lora
