// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "models/event_model.h"

#include "helpers.h"
#include "theme.h"

#include <QFont>

namespace sdrint::ui {

EventTableModel::EventTableModel(QObject* parent) : QAbstractTableModel(parent)
{
    connect(ThemeManager::instance(), &ThemeManager::changed, this, [this] {
        if (!m_rows.isEmpty())
            emit dataChanged(index(0, Source), index(int(m_rows.size()) - 1, Source), {Qt::ForegroundRole});
    });
}

void EventTableModel::setEvents(const QList<Event>& events)
{
    beginResetModel();
    m_rows = events;
    if (m_rows.size() > m_max)
        m_rows.resize(m_max);
    endResetModel();
}

void EventTableModel::prependEvents(const QList<Event>& newestFirst)
{
    if (newestFirst.isEmpty())
        return;
    const int n = int(std::min<qsizetype>(newestFirst.size(), m_max));
    beginInsertRows({}, 0, n - 1);
    m_rows = newestFirst.mid(0, n) + m_rows;
    endInsertRows();
    trim();
}

void EventTableModel::clear()
{
    beginResetModel();
    m_rows.clear();
    endResetModel();
}

void EventTableModel::trim()
{
    if (m_rows.size() <= m_max)
        return;
    beginRemoveRows({}, m_max, int(m_rows.size()) - 1);
    m_rows.resize(m_max);
    endRemoveRows();
}

int EventTableModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : int(m_rows.size());
}

int EventTableModel::columnCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : ColumnCount;
}

QVariant EventTableModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() >= m_rows.size())
        return {};
    const Event& e = m_rows.at(index.row());
    if (role == Qt::DisplayRole) {
        switch (index.column()) {
        case Time: return fmtDateTime(e.tsMs);
        case Source: return sourceName(e.source);
        case Station: return e.name.isEmpty() ? e.sourceId : e.name;
        case Summary: return e.summary;
        case Freq: return e.freqMhz > 0 ? QString::number(e.freqMhz, 'f', 3) : QString();
        case Altitude: return e.altitudeM ? QString::number(*e.altitudeM, 'f', 0) : QString();
        case Speed: return e.speedKmh ? QString::number(*e.speedKmh, 'f', 0) : QString();
        }
    } else if (role == Qt::ForegroundRole && index.column() == Source) {
        return theme().source(e.source);
    } else if (role == Qt::FontRole && (index.column() == Source || index.column() == Station)) {
        QFont f;
        f.setBold(true);
        return f;
    } else if (role == Qt::TextAlignmentRole && index.column() >= Freq) {
        return int(Qt::AlignRight | Qt::AlignVCenter);
    } else if (role == Qt::ToolTipRole && index.column() == Summary) {
        return e.summary;
    } else if (role == Qt::ToolTipRole && index.column() == Station && !e.name.isEmpty() && e.name != e.sourceId) {
        return e.sourceId;
    }
    return {};
}

QVariant EventTableModel::headerData(int section, Qt::Orientation o, int role) const
{
    if (o != Qt::Horizontal)
        return {};
    if (role == Qt::TextAlignmentRole && section >= Freq)
        return int(Qt::AlignRight | Qt::AlignVCenter);
    if (role != Qt::DisplayRole)
        return {};
    switch (section) {
    case Time: return tr("Time");
    case Source: return tr("Source");
    case Station: return tr("Station");
    case Summary: return tr("Summary");
    case Freq: return tr("MHz");
    case Altitude: return tr("Alt m");
    case Speed: return tr("km/h");
    }
    return {};
}

} // namespace sdrint::ui
