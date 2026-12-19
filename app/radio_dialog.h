// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// The dongles: what each one is doing, gain, frequency correction, squelch.
#pragma once

#include <QDialog>

class QLabel;

namespace sdrint::ui {

class AppContext;

class RadioDialog : public QDialog {
public:
    explicit RadioDialog(AppContext* ctx, QWidget* parent = nullptr);
};

} // namespace sdrint::ui
