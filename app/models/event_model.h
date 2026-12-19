// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Decoded events, newest first, for the Live table.
#pragma once

#include "core/event.h"

#include <QAbstractTableModel>
#include <QList>

namespace sdrint::ui {

class EventTableModel : public QAbstractTableModel {
    Q_OBJECT
public:
    enum Column { Time, Source, Station, Summary, Freq, Altitude, Speed, ColumnCount };

    explicit EventTableModel(QObject* parent = nullptr);

    void setEvents(const QList<Event>& events);   // newest first
    void prependEvents(const QList<Event>& newestFirst);
    void clear();
    void setMaxRows(int n) { m_max = n; }
    const Event& eventAt(int row) const { return m_rows.at(row); }

    int rowCount(const QModelIndex& parent = {}) const override;
    int columnCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QVariant headerData(int section, Qt::Orientation o, int role) const override;

private:
    void trim();
    QList<Event> m_rows;
    int m_max = 5000;
};

} // namespace sdrint::ui
