// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// The Scanlist tab: frequencies and ranges to listen in on, typed in or from
// the known lists (FRS, GMRS, CB), and the scan that goes over them and stops
// where somebody talks.
#pragma once

#include "radio/radio_manager.h"

#include <QWidget>
#include <functional>

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QTableView;

namespace sdrint::ui {

class AppContext;
class DonglePicker;
class ScanModel;
class ScanSort;

class ScanlistPage : public QWidget {
    Q_OBJECT
public:
    explicit ScanlistPage(AppContext* ctx, QWidget* parent = nullptr);

signals:
    void openSignal(double hz, sdrint::radio::Mode mode);

protected:
    void showEvent(QShowEvent* e) override;

private:
    void addTyped();
    void addPreset(radio::ScanPreset p, const QString& name);
    void startStop();
    void refresh();
    void activate(const QModelIndex& proxyIndex);
    void contextMenu(const QPoint& pos);
    QList<int> selectedRows() const;   // of the list, ascending
    void change(const QList<int>& rows, const std::function<void(radio::ScanEntry&)>& f);
    void remove(QList<int> rows);
    void message(const QString& text, bool bad = false);

    radio::RadioManager* m_radio;
    QLineEdit *m_freq, *m_name;
    QComboBox *m_mode, *m_step;
    QLabel *m_big, *m_state, *m_message, *m_count;
    QPushButton *m_start, *m_hold, *m_skip, *m_open;
    DonglePicker* m_dongle;
    QSpinBox *m_squelch, *m_resume;
    ScanModel* m_model;
    ScanSort* m_sort;
    QTableView* m_table;
};

} // namespace sdrint::ui
