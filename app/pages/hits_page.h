// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// The Sweep tab: type in a frequency or sweep a range; everything found is listed, and
// a double-click opens it in a tab of its own.
#pragma once

#include "radio/radio_manager.h"

#include <QWidget>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QSpinBox;
class QTableView;

namespace sdrint::ui {

class AppContext;
class DonglePicker;
class HitFilter;
class HitModel;
class VerifyDongles;
class SweepView;

class HitsPage : public QWidget {
    Q_OBJECT
public:
    explicit HitsPage(AppContext* ctx, QWidget* parent = nullptr);

signals:
    void openSignal(double hz, sdrint::radio::Mode mode);
    void openService(const QString& source);
    void openRadioSettings();

private:
    void openTyped();
    void startStop();
    void startSweep(bool learn);
    void refresh();
    void activate(const QModelIndex& proxyIndex);
    void contextMenu(const QPoint& pos);
    void setRangeFields(double lo, double hi);
    void message(const QString& text, bool bad);

    AppContext* m_ctx;
    radio::RadioManager* m_radio;
    QLineEdit *m_freq, *m_from, *m_to, *m_text;
    QComboBox *m_mode, *m_band, *m_show;
    QDoubleSpinBox* m_threshold;
    QSpinBox* m_identSec;
    QCheckBox* m_continuous;
    DonglePicker* m_dongle;
    VerifyDongles* m_verify;
    QPushButton* m_start;
    QProgressBar* m_progress;
    QLabel *m_status, *m_count;
    SweepView* m_view;
    HitModel* m_model;
    HitFilter* m_filter;
    QTableView* m_table;
};

} // namespace sdrint::ui
