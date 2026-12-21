// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Stations, aircraft and nodes (one row each) for the Stations table, and a
// proxy that filters them by receiver and text. Updates are merged row by
// row so the selection and scroll position survive a refresh.
#pragma once

#include "core/event.h"

#include <QAbstractTableModel>
#include <QHash>
#include <QSet>
#include <QSortFilterProxyModel>

namespace sdrint::ui {

class EntityTableModel : public QAbstractTableModel {
    Q_OBJECT
public:
    enum Column { Source, Station, Summary, Packets, Altitude, Speed, Position, FirstSeen, LastSeen, ColumnCount };
    static constexpr int SortRole = Qt::UserRole + 1;

    explicit EntityTableModel(QObject* parent = nullptr);

    void setEntities(const QList<EntityState>& list);
    const EntityState& entityAt(int row) const { return m_rows.at(row); }
    const EntityState* find(const QString& source, const QString& sourceId) const;
    void refreshTimes();   // "12 s ago" moves on

    int rowCount(const QModelIndex& parent = {}) const override;
    int columnCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QVariant headerData(int section, Qt::Orientation o, int role) const override;

private:
    static QString key(const EntityState& e) { return e.source + QLatin1Char('|') + e.sourceId; }
    void reindex();
    QList<EntityState> m_rows;
    QHash<QString, int> m_index;
};

class EntityFilterProxy : public QSortFilterProxyModel {
    Q_OBJECT
public:
    using QSortFilterProxyModel::QSortFilterProxyModel;
    void setSources(const QStringList& sources);
    void setText(const QString& text);
    void setOnlyWithPosition(bool on);

protected:
    bool filterAcceptsRow(int row, const QModelIndex& parent) const override;

private:
    QSet<QString> m_sources;
    bool m_allSources = true;
    bool m_onlyWithPosition = false;
    QString m_text;
};

} // namespace sdrint::ui
