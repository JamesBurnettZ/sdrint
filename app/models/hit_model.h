// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// The hit list as a table, and a proxy that filters it.
#pragma once

#include "radio/hits.h"

#include <QAbstractTableModel>
#include <QSortFilterProxyModel>

namespace sdrint::ui {

class HitModel : public QAbstractTableModel {
    Q_OBJECT
public:
    enum Column { Frequency, Protocol, Modulation, Width, Level, Active, Seen, LastHeard, Confidence, Note, ColumnCount };
    static constexpr int SortRole = Qt::UserRole + 1;

    explicit HitModel(radio::HitList* list, QObject* parent = nullptr);
    const radio::Hit& hitAt(int row) const { return m_rows.at(row); }
    void refreshTimes();

    int rowCount(const QModelIndex& parent = {}) const override;
    int columnCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QVariant headerData(int section, Qt::Orientation o, int role) const override;
    bool setData(const QModelIndex& index, const QVariant& value, int role) override;
    Qt::ItemFlags flags(const QModelIndex& index) const override;

private:
    void update();
    radio::HitList* m_list;
    QList<radio::Hit> m_rows;
};

class HitFilter : public QSortFilterProxyModel {
    Q_OBJECT
public:
    enum Show { Verified, Control, New, Ignored };
    using QSortFilterProxyModel::QSortFilterProxyModel;
    void setShow(Show s) { m_show = s; invalidateFilter(); }
    void setText(const QString& t) { m_text = t.trimmed(); invalidateFilter(); }

protected:
    bool filterAcceptsRow(int row, const QModelIndex& parent) const override;

private:
    Show m_show = Verified;
    QString m_text;
};

} // namespace sdrint::ui
