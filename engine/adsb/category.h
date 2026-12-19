// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#pragma once

#include <QString>

namespace sdrint::adsb {

// ADS-B emitter category, sent by the aircraft itself in its identification
// message (DF17/18 type codes 1-4, DO-260B 2.2.3.2.5.2). Code "A7" means
// set A (type code 4), category 7. Returns an empty string when the aircraft
// reports "no category information" (category 0) or for other type codes.
QString emitterCategoryCode(int typeCode, int category);

// Plain-language description, e.g. "A7" -> "Rotorcraft (helicopter)".
// Empty for unknown or reserved codes.
QString emitterCategoryName(const QString& code);
// Short label for tables: "Helicopter", "Heavy", "Light", ...
QString emitterCategoryShort(const QString& code);

bool isRotorcraftCategory(const QString& code);   // "A7"

// True for well-known ICAO type designators of helicopters (EC35, R44,
// H60, ...). Used for internet aircraft that carry a type code but no
// emitter category; a best guess, not a complete list.
bool isHelicopterType(const QString& icaoType);

} // namespace sdrint::adsb
