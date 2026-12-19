// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "adsb/category.h"

#include <QSet>

namespace sdrint::adsb {

namespace {

struct Cat {
    const char* code;
    const char* name;
    const char* shortName;
};

const Cat kCats[] = {
    {"A1", "Light (under 15,500 lb)", "Light"},
    {"A2", "Small (15,500 to 75,000 lb)", "Small"},
    {"A3", "Large (75,000 to 300,000 lb)", "Large"},
    {"A4", "High-vortex large (e.g. Boeing 757)", "Large (757)"},
    {"A5", "Heavy (over 300,000 lb)", "Heavy"},
    {"A6", "High performance (over 5 g and 400 kt)", "High perf."},
    {"A7", "Rotorcraft (helicopter)", "Helicopter"},
    {"B1", "Glider / sailplane", "Glider"},
    {"B2", "Lighter than air (balloon, airship)", "Balloon"},
    {"B3", "Parachutist / skydiver", "Parachutist"},
    {"B4", "Ultralight / hang glider / paraglider", "Ultralight"},
    {"B6", "Unmanned aerial vehicle (drone)", "Drone"},
    {"B7", "Space / trans-atmospheric vehicle", "Space"},
    {"C1", "Surface vehicle: emergency", "Emergency veh."},
    {"C2", "Surface vehicle: service", "Service veh."},
    {"C3", "Point obstacle (e.g. tethered balloon)", "Obstacle"},
    {"C4", "Cluster obstacle", "Obstacle"},
    {"C5", "Line obstacle", "Obstacle"},
};

const Cat* find(const QString& code)
{
    for (const Cat& c : kCats)
        if (code == QLatin1String(c.code))
            return &c;
    return nullptr;
}

} // namespace

QString emitterCategoryCode(int typeCode, int category)
{
    if (typeCode < 1 || typeCode > 4 || category <= 0 || category > 7)
        return QString();
    const char set = char('A' + (4 - typeCode));   // TC4 = A, TC3 = B, TC2 = C, TC1 = D
    return QStringLiteral("%1%2").arg(QLatin1Char(set)).arg(category);
}

QString emitterCategoryName(const QString& code)
{
    const Cat* c = find(code.trimmed().toUpper());
    return c ? QString::fromLatin1(c->name) : QString();
}

QString emitterCategoryShort(const QString& code)
{
    const Cat* c = find(code.trimmed().toUpper());
    return c ? QString::fromLatin1(c->shortName) : QString();
}

bool isRotorcraftCategory(const QString& code) { return code.trimmed().compare(QLatin1String("A7"), Qt::CaseInsensitive) == 0; }

bool isHelicopterType(const QString& icaoType)
{
    // ICAO Doc 8643 designators of common helicopters
    static const QSet<QString> kTypes = [] {
        QSet<QString> s;
        for (const char* t : {"R22",  "R44",  "R66",  "B06",  "B06T", "B47G", "B105", "B212", "B222", "B230", "B407",
                              "B412", "B427", "B429", "B430", "B505", "B525", "BK17", "EC20", "EC25", "EC30", "EC35",
                              "EC45", "EC55", "EC75", "H160", "AS32", "AS3B", "AS50", "AS55", "AS65", "A109", "A119",
                              "A129", "A139", "A149", "A169", "A189", "AW09", "EH10", "NH90", "S61",  "S64",  "S70",
                              "S76",  "S92",  "H60",  "H47",  "H46",  "H53",  "H53S", "H64",  "H1",   "UH1",  "UH1Y",
                              "H500", "H269", "MD52", "MD60", "EXPL", "EN28", "EN48", "GAZL", "LYNX", "PUMA", "ALO2",
                              "ALO3", "MI8",  "MI24", "MI26", "KA32", "K226", "CDUS", "HUCO", "ALH",  "TIGR", "SUCO"})
            s.insert(QString::fromLatin1(t));
        return s;
    }();
    return kTypes.contains(icaoType.trimmed().toUpper());
}

} // namespace sdrint::adsb
