// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Compact Position Reporting (airborne, 17-bit) as defined in DO-260B / ICAO Annex 10.
#pragma once

#include <cstdint>
#include <optional>

namespace sdrint::adsb::cpr {

struct LatLon {
    double lat;
    double lon;
};

int nl(double lat);
// Global decode from an even/odd pair; mostRecentOdd selects which frame's
// position is returned.
std::optional<LatLon> decodeGlobal(uint32_t evenLat, uint32_t evenLon, uint32_t oddLat, uint32_t oddLon,
                                   bool mostRecentOdd);
// Local decode of one frame relative to a reference position (valid within
// 180 NM of the reference).
LatLon decodeLocal(uint32_t lat, uint32_t lon, bool odd, double refLat, double refLon);
// Encode a position as an airborne CPR frame.
void encode(double lat, double lon, bool odd, uint32_t* latCpr, uint32_t* lonCpr);

} // namespace sdrint::adsb::cpr
