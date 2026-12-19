// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "adsb/military.h"

namespace sdrint::adsb {

namespace {

struct Block {
    uint32_t first, last;
    const char* what;
};

// ICAO address blocks used by military aircraft. Only well-established
// blocks are listed; extend as needed.
const Block kBlocks[] = {
    // United States: everything above the civil N-number range (A00001-ADF7C7)
    {0xADF7C8, 0xAFFFFF, "US military address block"},
    // United Kingdom military
    {0x43C000, 0x43CFFF, "UK military address block"},
};

struct Prefix {
    const char* prefix;
    const char* what;
};

// Callsign prefixes followed by a flight number (digits), e.g. RCH123.
const Prefix kPrefixes[] = {
    {"RCH", "USAF Air Mobility Command (Reach)"},
    {"REACH", "USAF Air Mobility Command (Reach)"},
    {"SAM", "USAF Special Air Mission"},
    {"SPAR", "USAF special airlift"},
    {"EVAC", "US aeromedical evacuation"},
    {"CNV", "US Navy"},
    {"NAVY", "US Navy"},
    {"VV", "US Navy"},
    {"PAT", "US Army priority air transport"},
    {"ARMY", "US Army"},
    {"TEAL", "USAF Reserve hurricane hunters"},
    {"RRR", "Royal Air Force"},
    {"ASCOT", "Royal Air Force"},
    {"CFC", "Canadian Forces"},
    {"GAF", "German Air Force"},
    {"FAF", "French Air Force"},
    {"CTM", "French Air Force"},
    {"IAM", "Italian Air Force"},
    {"BAF", "Belgian Air Component"},
    {"NAF", "Royal Netherlands Air Force"},
    {"NATO", "NATO"},
};

} // namespace

QString militaryReason(uint32_t icao, const QString& callsign, bool df19)
{
    if (df19)
        return QStringLiteral("DF19 military squitter");
    for (const Block& b : kBlocks)
        if (icao >= b.first && icao <= b.last)
            return QString::fromLatin1(b.what);
    const QString cs = callsign.trimmed().toUpper();
    if (cs == QLatin1String("AF1") || cs == QLatin1String("AF2"))
        return QStringLiteral("callsign %1 (US Air Force VIP)").arg(cs);
    for (const Prefix& p : kPrefixes) {
        const QString pre = QString::fromLatin1(p.prefix);
        if (cs.size() > pre.size() && cs.startsWith(pre) && cs.at(pre.size()).isDigit())
            return QStringLiteral("callsign %1 (%2)").arg(pre, QString::fromLatin1(p.what));
    }
    return {};
}

QString militaryReason(const QString& icaoHex, const QString& callsign)
{
    bool ok = false;
    const uint32_t icao = icaoHex.toUInt(&ok, 16);
    return militaryReason(ok ? icao : 0, callsign);
}

} // namespace sdrint::adsb
