// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// The full decoded packet of one event.
#pragma once

#include "core/event.h"

#include <QDialog>

namespace sdrint::ui {

class EventDialog : public QDialog {
    Q_OBJECT
public:
    explicit EventDialog(const Event& e, QWidget* parent = nullptr);

signals:
    void showOnMap(const QString& source, const QString& sourceId, double lat, double lon);
};

} // namespace sdrint::ui
