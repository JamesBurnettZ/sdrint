// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// What kind of traffic an AX.25 (amateur packet radio) frame is.
#pragma once

#include "aprs/ax25.h"
#include "core/event.h"

namespace sdrint::decode {

struct PacketKind {
    QString protocol;             // "APRS", "NET/ROM", "TCP/IP", "Winlink", "Packet"...
    QString type;                 // "Weather", "Connect request"...
    QString text;                 // its content, in the clear
    std::optional<Event> event;   // APRS: for the map and the station list
};

PacketKind packetKind(const aprs::Ax25Frame& f, qint64 nowMs, double freqMhz);

} // namespace sdrint::decode
