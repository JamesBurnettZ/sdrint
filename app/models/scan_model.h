// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// The scanlist as a table, and a proxy that sorts it.
#pragma once

#include "radio/radio_manager.h"

#include <QAbstractTableModel>
#include <QSortFilterProxyModel>

namespace sdrint::ui {

class ScanModel : public QAbstractTableModel {
    Q_OBJECT
public:
    enum Column { Frequency, Name, ModeCol, Step, LastHeard, Times, ColumnCount };
    static constexpr int SortRole = Qt::UserRole + 1;

    explicit ScanModel(radio::RadioManager* radio, QObject* parent = nullptr);
    const radio::ScanEntry& entryAt(int row) const { return m_rows.at(row); }
    void setPlaying(double hz);   // its row stands out; 0: none
    void refreshTimes();

    int rowCount(const QModelIndex& parent = {}) const override;
    int columnCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QVariant headerData(int section, Qt::Orientation o, int role) const override;
    bool setData(const QModelIndex& index, const QVariant& value, int role) override;
    Qt::ItemFlags flags(const QModelIndex& index) const override;

private:
    void update();
    radio::RadioManager* m_radio;
    QList<radio::ScanEntry> m_rows;
    double m_playing = 0;
};

class ScanSort : public QSortFilterProxyModel {
    Q_OBJECT
public:
    using QSortFilterProxyModel::QSortFilterProxyModel;

protected:
    bool lessThan(const QModelIndex& a, const QModelIndex& b) const override;   // "CB 2" before "CB 10"
};

} // namespace sdrint::ui
