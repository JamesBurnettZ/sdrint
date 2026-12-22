// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Short names for dongle lists: the brand ("NESDR SMArt v5", "RTL-SDR Blog V4",
// "RTL-SDR"), with "#1", "#2" when more than one of a kind is connected.
#pragma once

#include "device/device_backend.h"

#include <QHash>
#include <QList>
#include <QString>

namespace sdrint::device {

// The brand of one dongle, from its USB strings ("RTL-SDR" when they say nothing useful).
QString dongleBrand(const DongleInfo& d);

// id -> label for every dongle in the list. Dongles of the same brand (and
// computer) are numbered in serial-number order, so the numbers stay put.
QHash<QString, QString> dongleLabels(const QList<DongleInfo>& devices);

} // namespace sdrint::device
