// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// The lower half of the Data tab: every decoded packet, call and message
// as it arrives (and the stored history), of everybody or of one contact, with
// pause, clear, export (CSV / JSON Lines) and a detail dialog per row. What the
// Data tab is searched for applies here too.
#pragma once

#include "core/event.h"

#include <QWidget>

class QCheckBox;
class QLabel;
class QPushButton;
class QTableView;
class QTimer;

namespace sdrint::ui {

class AppContext;
class EventTableModel;

class PacketList : public QWidget {
    Q_OBJECT
public:
    explicit PacketList(AppContext* ctx, QWidget* parent = nullptr);

    struct Filter {
        int sources = EventFilter::All;
        QString text;
        int windowMin = 0;           // 0: all time
        bool onlyWithPosition = false;
    };
    void setFilter(const Filter& f);
    // Only what this one sent; an empty id: everybody's.
    void setStation(const QString& source, const QString& id, const QString& name = QString());
    QString station() const { return m_station; }
    void setTitle(const QString& t);   // instead of "All packets"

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
    QLabel* m_title;
    QPushButton* m_all;
    Filter m_filter;
    QString m_station, m_stationSource;
    QCheckBox* m_pause;
    QLabel* m_count;
    QTimer* m_flush;
    QList<Event> m_pending;   // oldest first
    qint64 m_clearedMs = 0;
    int m_request = 0;
    bool m_loading = false;
    bool m_truncated = false;
    QString m_allTitle;
};

} // namespace sdrint::ui
