// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "models/hit_model.h"

#include "helpers.h"
#include "theme.h"

#include <QDateTime>
#include <QFont>

namespace sdrint::ui {

HitModel::HitModel(radio::HitList* list, QObject* parent) : QAbstractTableModel(parent), m_list(list), m_rows(list->hits())
{
    connect(list, &radio::HitList::changed, this, &HitModel::update);
}

// Row by row, so the selection and the scroll position survive.
void HitModel::update()
{
    const QList<radio::Hit>& now = m_list->hits();
    for (int i = int(m_rows.size()) - 1; i >= 0; --i) {
        if (!m_list->find(m_rows[i].id)) {
            beginRemoveRows({}, i, i);
            m_rows.removeAt(i);
            endRemoveRows();
        }
    }
    // what is left is in the list's order
    for (int i = 0; i < m_rows.size() && i < now.size(); ++i)
        m_rows[i] = now[i];
    if (!m_rows.isEmpty())
        emit dataChanged(index(0, 0), index(int(m_rows.size()) - 1, ColumnCount - 1));
    if (now.size() > m_rows.size()) {
        beginInsertRows({}, int(m_rows.size()), int(now.size()) - 1);
        m_rows += now.mid(m_rows.size());
        endInsertRows();
    }
}

void HitModel::refreshTimes()
{
    if (!m_rows.isEmpty())
        emit dataChanged(index(0, LastHeard), index(int(m_rows.size()) - 1, LastHeard), {Qt::DisplayRole});
}

int HitModel::rowCount(const QModelIndex& p) const { return p.isValid() ? 0 : int(m_rows.size()); }
int HitModel::columnCount(const QModelIndex& p) const { return p.isValid() ? 0 : ColumnCount; }

QVariant HitModel::data(const QModelIndex& ix, int role) const
{
    if (!ix.isValid() || ix.row() >= m_rows.size())
        return {};
    const radio::Hit& h = m_rows[ix.row()];
    const int c = ix.column();
    const bool service = !h.service.isEmpty();
    if (role == Qt::DisplayRole || role == Qt::EditRole) {
        switch (c) {
        case Frequency: return QString::number(h.freqHz / 1e6, 'f', 4) + (h.isNew && role == Qt::DisplayRole ? QStringLiteral("  ●") : QString());
        case Protocol:
            return !h.control() ? h.protocol : h.protocol.isEmpty() ? tr("Control") : tr("%1 · Control").arg(h.protocol);
        case Modulation: return h.modulation;
        case Width: return h.widthHz > 0 ? tr("%1 kHz · %2").arg(h.widthHz / 1e3, 0, 'f', 1).arg(h.widthClass()) : QString();
        case Level: return h.snrDb > 0 ? tr("%1 dB").arg(h.snrDb, 0, 'f', 0) : QString();
        case Active: return h.looks > 0 ? tr("%1 %").arg(h.activePercent()) : QString();
        case Seen: return h.seen > 0 ? tr("%1×").arg(h.seen) : QString();
        case LastHeard: return h.lastMs ? fmtAgo(h.lastMs, QDateTime::currentMSecsSinceEpoch()) : QString();
        case Confidence:
            return service ? tr("Receiver") : h.ignored ? tr("Ignored")
                   : h.confidence == radio::Hit::Confirmed ? tr("Verified")
                                                           : tr("Added by you");
        case Note: return h.note;
        }
    } else if (role == SortRole) {
        switch (c) {
        case Frequency: return h.freqHz;
        case Width: return h.widthHz;
        case Level: return h.snrDb;
        case Active: return h.activePercent();
        case Seen: return h.seen;
        case LastHeard: return h.lastMs;
        case Confidence: return service ? 3 : int(h.confidence);
        default: return data(ix, Qt::DisplayRole).toString().toLower();
        }
    } else if (role == Qt::ForegroundRole) {
        const ThemeColors& t = theme();
        if (h.ignored)
            return t.muted;
        if (c == Protocol && service)
            return t.source(h.service);
        if (c == Protocol && h.confidence == radio::Hit::Confirmed)
            return t.accent;
        if (c == Confidence)
            return h.confidence == radio::Hit::Confirmed ? t.ok : t.muted;
    } else if (role == Qt::FontRole && (c == Frequency || c == Protocol)) {
        QFont f;
        f.setBold(true);
        return f;
    } else if (role == Qt::TextAlignmentRole && c >= Level && c <= Seen) {
        return int(Qt::AlignRight | Qt::AlignVCenter);
    } else if (role == Qt::ToolTipRole) {
        if (c == Frequency && h.isNew)
            return tr("New since the list was last marked as known");
        if (c == Protocol && h.channel == decode::ChannelUse::Control)
            return tr("Control channel of a trunked system: verified by the control messages it sends all the time");
        if (c == Protocol && h.markedControl)
            return tr("Marked as control by you");
        if (c == Active)
            return tr("How many of the sweeps found it transmitting");
        if (c == LastHeard && h.lastMs)
            return fmtDateTime(h.lastMs);
        if (c == Note)
            return tr("Double-click to write a note");
    }
    return {};
}

QVariant HitModel::headerData(int s, Qt::Orientation o, int role) const
{
    if (o != Qt::Horizontal || role != Qt::DisplayRole)
        return {};
    switch (s) {
    case Frequency: return tr("MHz");
    case Protocol: return tr("Protocol");
    case Modulation: return tr("Modulation");
    case Width: return tr("Width");
    case Level: return tr("Level");
    case Active: return tr("Active");
    case Seen: return tr("Seen");
    case LastHeard: return tr("Last heard");
    case Confidence: return tr("Status");
    case Note: return tr("Note");
    }
    return {};
}

bool HitModel::setData(const QModelIndex& ix, const QVariant& v, int role)
{
    if (role != Qt::EditRole || ix.column() != Note)
        return false;
    m_rows[ix.row()].note = v.toString();
    m_list->setNote(m_rows[ix.row()].id, v.toString());
    return true;
}

Qt::ItemFlags HitModel::flags(const QModelIndex& ix) const
{
    Qt::ItemFlags f = QAbstractTableModel::flags(ix);
    if (ix.isValid() && ix.column() == Note && m_rows[ix.row()].service.isEmpty())
        f |= Qt::ItemIsEditable;
    return f;
}

bool HitFilter::filterAcceptsRow(int row, const QModelIndex&) const
{
    const radio::Hit& h = static_cast<HitModel*>(sourceModel())->hitAt(row);
    if (m_show == Ignored ? !h.ignored : h.ignored || !h.listed())
        return false;
    if ((m_show == New && !h.isNew) || (m_show == Control && !h.control()))
        return false;
    if (m_text.isEmpty())
        return true;
    return QString::number(h.freqHz / 1e6, 'f', 4).contains(m_text) || h.protocol.contains(m_text, Qt::CaseInsensitive)
           || (h.control() && HitModel::tr("Control").contains(m_text, Qt::CaseInsensitive))
           || h.modulation.contains(m_text, Qt::CaseInsensitive) || h.note.contains(m_text, Qt::CaseInsensitive);
}

} // namespace sdrint::ui
