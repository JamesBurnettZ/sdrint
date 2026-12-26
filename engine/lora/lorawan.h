// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// What a LoRaWAN packet says in the clear (LoRaWAN 1.0 / 1.1 PHYPayload):
// its type, and for data the device address, frame counter and port, for a
// join request the device's and the join server's EUIs. The application
// payload is encrypted with the device's own key and is only counted. Field
// layout from the LoRa Alliance's public specification.
#pragma once

#include "core/event.h"

#include <QByteArray>
#include <QString>
#include <optional>

namespace sdrint::lora {

inline constexpr int kLorawanSyncWord = 0x34;   // public networks (The Things Network, Helium, ...)

struct LorawanFrame {
    enum Type { JoinRequest, JoinAccept, UnconfirmedUp, UnconfirmedDown, ConfirmedUp, ConfirmedDown, RejoinRequest, Proprietary };
    Type type = Proprietary;
    bool uplink() const { return type == JoinRequest || type == UnconfirmedUp || type == ConfirmedUp || type == RejoinRequest; }
    bool data() const { return type >= UnconfirmedUp && type <= ConfirmedDown; }
    // data
    quint32 devAddr = 0;
    quint16 fcnt = 0;
    int fport = -1;           // none: only MAC commands
    int foptsLength = 0;
    bool adr = false, ack = false;
    int payloadLength = 0;    // encrypted
    // join request
    QByteArray joinEui, devEui;   // most significant byte first
    quint16 devNonce = 0;
};

std::optional<LorawanFrame> parseLorawan(const QByteArray& phyPayload);
QString lorawanTypeName(LorawanFrame::Type t);
// "70-B3-D5-..." style, most significant byte first
QString euiText(const QByteArray& eui);
// The network a device address belongs to, when it is a well-known one.
QString lorawanNetworkOf(quint32 devAddr);

struct LoraRadioInfo {
    double freqHz = 0;
    int sf = 0;
    double bandwidth = 0;
    double rssiDb = 0;
    double snrDb = 0;
    double cfoHz = 0;
    int syncWord = -1;
};

// A LoRaWAN packet as an event (source radio): one contact per device.
Event lorawanEvent(const LorawanFrame& f, const LoraRadioInfo& r, qint64 tsMs);
// Any other LoRa packet: its bytes, as text when they are text.
Event loraRawEvent(const QByteArray& payload, const LoraRadioInfo& r, qint64 tsMs);
// The radio part every LoRa event of the LoRa tab carries.
void addLoraRadio(Event& e, const LoraRadioInfo& r);

} // namespace sdrint::lora
