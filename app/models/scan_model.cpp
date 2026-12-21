// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "models/scan_model.h"

#include "core/event.h"
#include "helpers.h"
#include "theme.h"

#include <QCollator>
#include <QFont>
#include <cmath>

namespace sdrint::ui {

namespace {
QString mhz(double hz)   // four decimals, more only where they are needed
{
    const bool fine = std::fabs(hz / 100 - std::round(hz / 100)) > 0.001;
    return QString::number(hz / 1e6, 'f', fine ? 6 : 4);
}
} // namespace

ScanModel::ScanModel(radio::RadioManager* radio, QObject* parent) : QAbstractTableModel(parent), m_radio(radio), m_rows(radio->scanlist())
{
    connect(radio, &radio::RadioManager::scanlistChanged, this, &ScanModel::update);
}

void ScanModel::update()
{
    const QList<radio::ScanEntry>& now = m_radio->scanlist();
    if (now.size() != m_rows.size()) {
        beginResetModel();
        m_rows = now;
        endResetModel();
    } else if (!m_rows.isEmpty()) {
        m_rows = now;
        emit dataChanged(index(0, 0), index(int(m_rows.size()) - 1, ColumnCount - 1));
    }
}

void ScanModel::setPlaying(double hz)
{
    if (hz == m_playing)
        return;
    m_playing = hz;
    if (!m_rows.isEmpty())
        emit dataChanged(index(0, 0), index(int(m_rows.size()) - 1, ColumnCount - 1), {Qt::ForegroundRole, Qt::FontRole});
}

void ScanModel::refreshTimes()
{
    if (!m_rows.isEmpty())
        emit dataChanged(index(0, LastHeard), index(int(m_rows.size()) - 1, LastHeard), {Qt::DisplayRole});
}

int ScanModel::rowCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : int(m_rows.size()); }
int ScanModel::columnCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : ColumnCount; }

QVariant ScanModel::data(const QModelIndex& ix, int role) const
{
    if (!ix.isValid() || ix.row() >= m_rows.size())
        return {};
    const radio::ScanEntry& e = m_rows.at(ix.row());
    const int col = ix.column();
    const bool playing = m_playing > 0 && e.on && e.covers(m_playing);
    switch (role) {
    case Qt::CheckStateRole:
        return col == Frequency ? QVariant(e.on ? Qt::Checked : Qt::Unchecked) : QVariant();
    case Qt::EditRole:
        return col == Name ? QVariant(e.name) : QVariant();
    case Qt::DisplayRole:
        switch (col) {
        case Frequency: return e.isRange() ? QStringLiteral("%1 – %2").arg(mhz(e.loHz), mhz(e.hiHz)) : mhz(e.loHz);
        case Name: return e.name;
        case ModeCol: return radio::modeLabel(e.mode);
        case Step: return e.isRange() ? tr("%1 kHz · %2 channels").arg(e.stepHz / 1000).arg(e.channels()) : QString();
        case LastHeard:
            if (!e.heard)
                return QString();
            return e.isRange() ? QStringLiteral("%1 · %2").arg(fmtAgo(e.lastMs, nowUtcMs()), mhz(e.lastHz)) : fmtAgo(e.lastMs, nowUtcMs());
        case Times: return e.heard ? QString::number(e.heard) : QString();
        }
        break;
    case SortRole:
        switch (col) {
        case Frequency: return e.loHz;
        case Name: return e.name;
        case ModeCol: return radio::modeLabel(e.mode);
        case Step: return e.channels();
        case LastHeard: return e.lastMs;
        case Times: return e.heard;
        }
        break;
    case Qt::ForegroundRole:
        return playing ? QVariant(theme().ok) : !e.on ? QVariant(theme().muted) : QVariant();
    case Qt::FontRole:
        if (playing) {
            QFont f;
            f.setBold(true);
            return f;
        }
        break;
    case Qt::ToolTipRole:
        if (col == LastHeard && e.heard)
            return fmtDateTime(e.lastMs);
        break;
    }
    return {};
}

QVariant ScanModel::headerData(int section, Qt::Orientation o, int role) const
{
    if (o != Qt::Horizontal || role != Qt::DisplayRole)
        return {};
    switch (section) {
    case Frequency: return tr("MHz");
    case Name: return tr("Name");
    case ModeCol: return tr("Mode");
    case Step: return tr("Range step");
    case LastHeard: return tr("Last heard");
    case Times: return tr("Stops");
    }
    return {};
}

Qt::ItemFlags ScanModel::flags(const QModelIndex& ix) const
{
    Qt::ItemFlags f = QAbstractTableModel::flags(ix);
    if (ix.column() == Frequency)
        f |= Qt::ItemIsUserCheckable;
    if (ix.column() == Name)
        f |= Qt::ItemIsEditable;
    return f;
}

bool ScanModel::setData(const QModelIndex& ix, const QVariant& v, int role)
{
    if (!ix.isValid() || ix.row() >= m_rows.size())
        return false;
    QList<radio::ScanEntry> list = m_radio->scanlist();
    if (role == Qt::CheckStateRole && ix.column() == Frequency)
        list[ix.row()].on = v.toInt() == Qt::Checked;
    else if (role == Qt::EditRole && ix.column() == Name)
        list[ix.row()].name = v.toString().trimmed().left(200);
    else
        return false;
    m_radio->setScanlist(list);
    return true;
}

bool ScanSort::lessThan(const QModelIndex& a, const QModelIndex& b) const
{
    if (a.column() != ScanModel::Name)
        return QSortFilterProxyModel::lessThan(a, b);
    static const QCollator c = [] {
        QCollator x;
        x.setNumericMode(true);
        x.setCaseSensitivity(Qt::CaseInsensitive);
        return x;
    }();
    return c.compare(a.data(ScanModel::SortRole).toString(), b.data(ScanModel::SortRole).toString()) < 0;
}

} // namespace sdrint::ui
