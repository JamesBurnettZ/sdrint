// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Best-effort recognition of military aircraft in ADS-B / Mode S. Nothing in
// ADS-B says "military", so this uses public conventions:
//   - ICAO 24-bit address blocks that states assign to military aircraft,
//   - well-known military callsign prefixes,
//   - DF19 (military extended squitter) frames.
// It finds most military aircraft that broadcast at all, but not every one,
// and it can mislabel a government aircraft as military. Many military
// aircraft fly with ADS-B off and are never seen.
#pragma once

#include <QString>
#include <cstdint>

namespace sdrint::adsb {

// Reason the aircraft looks military ("US military address block",
// "callsign RCH (USAF Air Mobility Command)", "DF19 military squitter"),
// or an empty string for civil.
QString militaryReason(uint32_t icao, const QString& callsign, bool df19 = false);
inline bool isMilitary(uint32_t icao, const QString& callsign, bool df19 = false)
{
    return !militaryReason(icao, callsign, df19).isEmpty();
}
// Same for an ICAO address given as hex text ("ae1234").
QString militaryReason(const QString& icaoHex, const QString& callsign);

} // namespace sdrint::adsb
