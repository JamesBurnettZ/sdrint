// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Live: every decoded packet as it arrives (and the stored history), with
// source chips, text filter, time window, pause, clear, export (CSV / JSON
// Lines) and a detail dialog per row.
#pragma once

#include "core/event.h"

#include <QWidget>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QTableView;
class QTimer;

namespace sdrint::ui {

class AppContext;
class EventTableModel;
class SourceChips;

class LivePage : public QWidget {
    Q_OBJECT
public:
    explicit LivePage(AppContext* ctx, QWidget* parent = nullptr);

    // Shows only this station (used by "Packets" on the Stations page).
    void setSearchText(const QString& text);

signals:
    void eventActivated(const sdrint::Event& e);
    void showOnMap(const QString& source, const QString& sourceId, double lat, double lon);

private:
    EventFilter currentFilter() const;
    void reload();
    void onEvent(const Event& e);
    void flushPending();
    void exportEvents(bool jsonl);
    void updateCount();

    AppContext* m_ctx;
    EventTableModel* m_model;
    QTableView* m_table;
    SourceChips* m_chips;
    QLineEdit* m_text;
    QComboBox* m_window;
    QCheckBox* m_position;
    QCheckBox* m_pause;
    QLabel* m_count;
    QTimer* m_flush;
    QTimer* m_textDelay;
    QList<Event> m_pending;   // oldest first
    qint64 m_clearedMs = 0;
    int m_request = 0;
    bool m_loading = false;
    bool m_truncated = false;
};

} // namespace sdrint::ui
