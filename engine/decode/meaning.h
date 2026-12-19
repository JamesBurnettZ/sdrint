// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#pragma once

#include <QString>

namespace sdrint::decode {

// What a decoded line means to a person. kind is one of voice, gps, text,
// weather, id, sensor; empty for technical detail (frame headers, hex, ...).
struct Meaning {
    QString kind;
    QString text;   // the same in plain words
};
Meaning meaning(const QString& protocol, const QString& line);

} // namespace sdrint::decode
