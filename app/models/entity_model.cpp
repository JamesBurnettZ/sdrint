// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "models/entity_model.h"

#include "helpers.h"
#include "map/coords.h"
#include "theme.h"

#include <QFont>

namespace sdrint::ui {

namespace {

bool sameEntity(const EntityState& a, const EntityState& b)
{
    return a.lastSeenMs == b.lastSeenMs && a.eventCount == b.eventCount && a.name == b.name
           && a.lastSummary == b.lastSummary && a.lat == b.lat && a.lon == b.lon && a.altitudeM == b.altitudeM
           && a.speedKmh == b.speedKmh && a.firstSeenMs == b.firstSeenMs;
}

} // namespace

EntityTableModel::EntityTableModel(QObject* parent) : QAbstractTableModel(parent)
{
    connect(ThemeManager::instance(), &ThemeManager::changed, this, [this] {
        if (!m_rows.isEmpty())
            emit dataChanged(index(0, Source), index(int(m_rows.size()) - 1, Source), {Qt::ForegroundRole});
    });
}

void EntityTableModel::reindex()
{
    m_index.clear();
    m_index.reserve(m_rows.size());
    for (int i = 0; i < m_rows.size(); ++i)
        m_index.insert(key(m_rows.at(i)), i);
}

void EntityTableModel::setEntities(const QList<EntityState>& list)
{
    QHash<QString, const EntityState*> incoming;
    incoming.reserve(list.size());
    for (const EntityState& e : list)
        incoming.insert(key(e), &e);

    // remove rows that are gone (from the bottom, in runs)
    for (int i = int(m_rows.size()) - 1; i >= 0;) {
        if (incoming.contains(key(m_rows.at(i)))) {
            --i;
            continue;
        }
        int first = i;
        while (first > 0 && !incoming.contains(key(m_rows.at(first - 1))))
            --first;
        beginRemoveRows({}, first, i);
        m_rows.erase(m_rows.begin() + first, m_rows.begin() + i + 1);
        endRemoveRows();
        i = first - 1;
    }
    reindex();

    // update rows in place
    for (int i = 0; i < m_rows.size(); ++i) {
        const EntityState* n = incoming.value(key(m_rows.at(i)));
        if (n && !sameEntity(*n, m_rows.at(i))) {
            m_rows[i] = *n;
            emit dataChanged(index(i, 0), index(i, ColumnCount - 1));
        }
    }

    // append new ones
    QList<EntityState> added;
    for (const EntityState& e : list)
        if (!m_index.contains(key(e)))
            added.append(e);
    if (!added.isEmpty()) {
        const int first = int(m_rows.size());
        beginInsertRows({}, first, first + int(added.size()) - 1);
        m_rows += added;
        endInsertRows();
        reindex();
    }
}

const EntityState* EntityTableModel::find(const QString& source, const QString& sourceId) const
{
    auto it = m_index.constFind(source + QLatin1Char('|') + sourceId);
    return it == m_index.cend() ? nullptr : &m_rows.at(it.value());
}

void EntityTableModel::refreshTimes()
{
    if (!m_rows.isEmpty())
        emit dataChanged(index(0, LastSeen), index(int(m_rows.size()) - 1, LastSeen), {Qt::DisplayRole});
}

int EntityTableModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : int(m_rows.size());
}

int EntityTableModel::columnCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : ColumnCount;
}

QVariant EntityTableModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() >= m_rows.size())
        return {};
    const EntityState& e = m_rows.at(index.row());
    const int col = index.column();
    if (role == Qt::DisplayRole) {
        switch (col) {
        case Source:
            // what it is, as far as it is known: the protocol, else the frequency
            if (e.source == kSourceVoice)
                return e.sourceId;
            if (e.source == kSourceRadio)
                return e.sourceId.section(QLatin1Char(' '), 0, 0);
            return sourceName(e.source);
        case Station:
            if (e.source == kSourceVoice)   // the frequency is in the Source column
                return e.name.isEmpty() ? tr("Analog voice") : e.name;
            return !e.name.isEmpty() && e.name != e.sourceId ? QStringLiteral("%1 (%2)").arg(e.name, e.sourceId) : e.sourceId;
        case Summary: return e.lastSummary;
        case Packets: return QString::number(e.eventCount);
        case Altitude: return e.altitudeM ? QString::number(*e.altitudeM, 'f', 0) : QString();
        case Speed: return e.speedKmh ? QString::number(*e.speedKmh, 'f', 0) : QString();
        case Position: return e.lat && e.lon ? map::formatDecimal(*e.lat, *e.lon, 4) : QString();
        case FirstSeen: return fmtDateTime(e.firstSeenMs);
        case LastSeen: return fmtAgo(e.lastSeenMs, nowUtcMs());
        }
    } else if (role == SortRole) {
        switch (col) {
        case Source: return e.source;
        case Station: return (e.name.isEmpty() ? e.sourceId : e.name).toLower();
        case Summary: return e.lastSummary.toLower();
        case Packets: return e.eventCount;
        case Altitude: return e.altitudeM ? QVariant(*e.altitudeM) : QVariant(-1e12);
        case Speed: return e.speedKmh ? QVariant(*e.speedKmh) : QVariant(-1e12);
        case Position: return e.lat ? QVariant(*e.lat) : QVariant(-1e12);
        case FirstSeen: return e.firstSeenMs;
        case LastSeen: return e.lastSeenMs;
        }
    } else if (role == Qt::ForegroundRole && col == Source) {
        return theme().source(e.source);
    } else if (role == Qt::FontRole && (col == Source || col == Station)) {
        QFont f;
        f.setBold(true);
        return f;
    } else if (role == Qt::TextAlignmentRole && (col == Packets || col == Altitude || col == Speed)) {
        return int(Qt::AlignRight | Qt::AlignVCenter);
    } else if (role == Qt::ToolTipRole) {
        if (col == Summary)
            return e.lastSummary;
        if (col == LastSeen)
            return fmtDateTime(e.lastSeenMs);
    }
    return {};
}

QVariant EntityTableModel::headerData(int section, Qt::Orientation o, int role) const
{
    if (o != Qt::Horizontal)
        return {};
    if (role == Qt::TextAlignmentRole && (section == Packets || section == Altitude || section == Speed))
        return int(Qt::AlignRight | Qt::AlignVCenter);
    if (role != Qt::DisplayRole)
        return {};
    switch (section) {
    case Source: return tr("Source");
    case Station: return tr("Station");
    case Summary: return tr("Last message");
    case Packets: return tr("Packets");
    case Altitude: return tr("Alt m");
    case Speed: return tr("km/h");
    case Position: return tr("Position");
    case FirstSeen: return tr("First seen");
    case LastSeen: return tr("Last seen");
    }
    return {};
}

void EntityFilterProxy::setSources(const QStringList& sources)
{
    m_sources = QSet<QString>(sources.begin(), sources.end());
    m_allSources = false;
    invalidateFilter();
}

void EntityFilterProxy::setText(const QString& text)
{
    m_text = text.trimmed();
    invalidateFilter();
}

void EntityFilterProxy::setOnlyWithPosition(bool on)
{
    m_onlyWithPosition = on;
    invalidateFilter();
}

bool EntityFilterProxy::filterAcceptsRow(int row, const QModelIndex&) const
{
    auto* m = static_cast<EntityTableModel*>(sourceModel());
    const EntityState& e = m->entityAt(row);
    if (!m_allSources && !m_sources.contains(e.source))
        return false;
    if (m_onlyWithPosition && !(e.lat && e.lon))
        return false;
    if (m_text.isEmpty())
        return true;
    return e.sourceId.contains(m_text, Qt::CaseInsensitive) || e.name.contains(m_text, Qt::CaseInsensitive)
           || e.lastSummary.contains(m_text, Qt::CaseInsensitive);
}

} // namespace sdrint::ui
