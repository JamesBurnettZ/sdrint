// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// The Tuner tab: type in a frequency and listen to it here, with the spectrum,
// waterfall, sound and decoders of a frequency tab (the same widget), or open
// it in a tab of its own.
#pragma once

#include "radio/radio_manager.h"

#include <QWidget>

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QVBoxLayout;

namespace sdrint::ui {

class AppContext;
class SignalTab;

class TunerPage : public QWidget {
    Q_OBJECT
public:
    explicit TunerPage(AppContext* ctx, QWidget* parent = nullptr);
    quint64 id() const;   // the signal tuned here; 0: none

signals:
    void openSignal(double hz, sdrint::radio::Mode mode);   // in a tab of its own
    void openCodecs();

private:
    bool typed(double* hz, radio::Mode* mode);
    void tune();
    void stop();
    void check();   // the signal may have been closed elsewhere

    AppContext* m_ctx;
    radio::RadioManager* m_radio;
    QLineEdit* m_freq;
    QComboBox* m_mode;
    QPushButton *m_stop;
    QLabel *m_message, *m_empty;
    QVBoxLayout* m_body;
    SignalTab* m_view = nullptr;
};

} // namespace sdrint::ui
