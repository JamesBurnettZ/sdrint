// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#pragma once

#include "core/event.h"

#include <QIODevice>
#include <QJsonObject>

namespace sdrint {

QJsonObject eventToJson(const Event& e);
QString csvField(const QString& s);
QString csvHeader();
QString eventToCsvRow(const Event& e);

// Write events (in the given order) as CSV with a header line.
bool writeCsv(QIODevice& out, const QList<Event>& events);
// Write events as JSON Lines: one compact JSON object per line.
bool writeJsonLines(QIODevice& out, const QList<Event>& events);

} // namespace sdrint
