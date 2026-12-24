// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "pages/packet_list.h"

#include "app_context.h"
#include "core/export.h"
#include "helpers.h"
#include "models/event_model.h"
#include "widgets/map_view.h"

#include <QCheckBox>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTableView>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <memory>

namespace sdrint::ui {

namespace {
constexpr int kMaxRows = 5000;
constexpr int kLoadRows = 2000;
}

PacketList::PacketList(AppContext* ctx, QWidget* parent) : QWidget(parent), m_ctx(ctx)
{
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(0, 4, 0, 0);
    v->setSpacing(8);

    auto* bar = new QHBoxLayout;
    bar->setSpacing(10);
    m_title = heading(tr("All packets"), this);
    m_title->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);   // a long name never widens the window
    bar->addWidget(m_title, 1);
    m_all = new QPushButton(tr("Show all"), this);
    m_all->setToolTip(tr("Show the packets of all contacts again"));
    m_all->hide();
    bar->addWidget(m_all);
    connect(m_all, &QPushButton::clicked, this, [this] { setStation({}, {}); });
    m_pause = new QCheckBox(tr("Pause"), this);
    m_pause->setToolTip(tr("Stop adding new packets to the list (they are still stored)"));
    bar->addWidget(m_pause);
    auto* clear = new QPushButton(tr("Clear"), this);
    clear->setToolTip(tr("Hide the packets received so far (they stay in the database)"));
    bar->addWidget(clear);
    auto* csv = new QPushButton(tr("CSV…"), this);
    csv->setToolTip(tr("Export the packets matching the filter as CSV"));
    auto* jsonl = new QPushButton(tr("JSONL…"), this);
    jsonl->setToolTip(tr("Export the packets matching the filter as JSON Lines"));
    bar->addWidget(csv);
    bar->addWidget(jsonl);
    v->addLayout(bar);

    m_model = new EventTableModel(this);
    m_model->setMaxRows(kMaxRows);
    m_table = new QTableView(this);
    m_table->setModel(m_model);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setAlternatingRowColors(true);
    m_table->setShowGrid(false);
    m_table->setWordWrap(false);
    m_table->verticalHeader()->hide();
    m_table->verticalHeader()->setDefaultSectionSize(m_table->fontMetrics().height() + 8);
    QHeaderView* hh = m_table->horizontalHeader();
    hh->setHighlightSections(false);
    hh->setSectionResizeMode(QHeaderView::Interactive);
    hh->setSectionResizeMode(EventTableModel::Summary, QHeaderView::Stretch);
    const int cw = m_table->fontMetrics().horizontalAdvance(QLatin1Char('0'));
    m_table->setColumnWidth(EventTableModel::Time, cw * 21);
    m_table->setColumnWidth(EventTableModel::Source, cw * 12);
    m_table->setColumnWidth(EventTableModel::Station, cw * 16);
    m_table->setColumnWidth(EventTableModel::Freq, cw * 10);
    m_table->setColumnWidth(EventTableModel::Altitude, cw * 8);
    m_table->setColumnWidth(EventTableModel::Speed, cw * 7);
    v->addWidget(m_table, 1);
    m_count = mutedLabel(QString(), this);
    v->addWidget(m_count);

    auto activate = [this](const QModelIndex& i) {
        if (i.isValid())
            emit eventActivated(m_model->eventAt(i.row()));
    };
    connect(m_table, &QTableView::activated, this, activate);
    // a click shows the station on the map: where this packet says it is, or
    // where it was last heard
    connect(m_table, &QTableView::clicked, this, [this](const QModelIndex& i) {
        if (!i.isValid())
            return;
        const Event e = m_model->eventAt(i.row());
        if (e.hasPosition()) {
            emit showOnMap(e.source, e.sourceId, *e.lat, *e.lon);
            return;
        }
        const auto& markers = MapModel::of(m_ctx)->markers();
        const auto it = markers.find(e.source + QLatin1Char('|') + e.sourceId);
        if (it != markers.end())
            emit showOnMap(e.source, e.sourceId, it->lat, it->lon);
    });

    m_flush = new QTimer(this);
    m_flush->setSingleShot(true);
    m_flush->setInterval(250);
    connect(m_flush, &QTimer::timeout, this, &PacketList::flushPending);
    connect(m_pause, &QCheckBox::toggled, this, [this](bool on) {
        if (!on)
            reload();
        updateCount();
    });
    connect(clear, &QPushButton::clicked, this, [this] {
        m_clearedMs = nowUtcMs();
        m_pending.clear();
        m_model->clear();
        m_truncated = false;
        updateCount();
    });
    connect(csv, &QPushButton::clicked, this, [this] { exportEvents(false); });
    connect(jsonl, &QPushButton::clicked, this, [this] { exportEvents(true); });

    DatabaseService* db = ctx->engine()->db;
    connect(db, &DatabaseService::eventsResult, this, [this](int id, const QList<Event>& events) {
        if (id != m_request)
            return;
        m_loading = false;
        m_truncated = events.size() >= kLoadRows;
        // live events that came in while loading and are not in the result
        const qint64 newest = events.isEmpty() ? 0 : events.first().tsMs;
        QList<Event> merged;
        for (auto it = m_pending.crbegin(); it != m_pending.crend(); ++it)
            if (it->tsMs > newest)
                merged.append(*it);
        m_pending.clear();
        merged += events;
        m_model->setEvents(merged);
        updateCount();
    });
    connect(db, &DatabaseService::opened, this, [this](bool ok) {
        if (ok)
            reload();
    });
    connect(ctx->engine(), &Engine::eventDecoded, this, &PacketList::onEvent);
    reload();
}

void PacketList::setFilter(const Filter& f)
{
    m_filter = f;
    reload();
}

void PacketList::setTitle(const QString& t)
{
    m_allTitle = t;
    if (m_station.isEmpty())
        m_title->setText(t);
}

void PacketList::setStation(const QString& source, const QString& id, const QString& name)
{
    if (id == m_station && source == m_stationSource)
        return;
    m_station = id;
    m_stationSource = source;
    m_title->setText(id.isEmpty() ? (m_allTitle.isEmpty() ? tr("All packets") : m_allTitle) : tr("Packets of %1").arg(name.isEmpty() || name == id ? id : QStringLiteral("%1 (%2)").arg(name, id)));
    m_all->setVisible(!id.isEmpty());
    reload();
}

EventFilter PacketList::currentFilter() const
{
    EventFilter f;
    f.sources = m_filter.sources;
    f.station = m_station;
    f.stationSource = m_stationSource;
    if (m_station.isEmpty())   // it may have been found by its name, which is not in its packets
        f.text = m_filter.text.trimmed().left(200);
    f.windowMs = qint64(m_filter.windowMin) * 60000;
    f.sinceMs = m_clearedMs;
    f.onlyWithPosition = m_filter.onlyWithPosition;
    f.limit = kLoadRows;
    return f;
}

void PacketList::reload()
{
    m_pending.clear();
    m_loading = true;
    m_request = m_ctx->engine()->db->requestEvents(currentFilter());
    updateCount();
}

void PacketList::onEvent(const Event& e)
{
    if (m_pause->isChecked() && !m_loading)
        return;
    if (!currentFilter().matches(e, nowUtcMs()))
        return;
    m_pending.append(e);
    if (!m_loading && !m_flush->isActive())
        m_flush->start();
}

void PacketList::flushPending()
{
    if (m_loading || m_pending.isEmpty())
        return;
    QList<Event> batch;
    batch.reserve(m_pending.size());
    for (auto it = m_pending.crbegin(); it != m_pending.crend(); ++it)
        batch.append(*it);
    m_pending.clear();
    m_model->prependEvents(batch);
    updateCount();
}

void PacketList::updateCount()
{
    QString t = tr("%n packet(s)", nullptr, m_model->rowCount());
    if (m_loading)
        t += tr(" · loading…");
    else if (m_truncated)
        t += tr(" · showing the latest %1 stored; search or export for more").arg(kLoadRows);
    if (m_pause->isChecked())
        t += tr(" · paused");
    t += tr(" · click a row to show it on the map, double-click for the full packet");
    m_count->setText(t);
}

void PacketList::exportEvents(bool jsonl)
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    const QString suggested = dir + (jsonl ? QStringLiteral("/sdrint-events.jsonl") : QStringLiteral("/sdrint-events.csv"));
    const QString path = QFileDialog::getSaveFileName(this, tr("Export packets"), suggested,
                                                      jsonl ? tr("JSON Lines (*.jsonl)") : tr("CSV (*.csv)"));
    if (path.isEmpty())
        return;
    EventFilter f = currentFilter();
    f.limit = 10000000;
    DatabaseService* db = m_ctx->engine()->db;
    const int id = db->requestEvents(f);
    auto conn = std::make_shared<QMetaObject::Connection>();
    *conn = connect(db, &DatabaseService::eventsResult, this, [this, id, path, jsonl, conn](int rid, const QList<Event>& events) {
        if (rid != id)
            return;
        disconnect(*conn);
        QSaveFile out(path);
        bool ok = out.open(QIODevice::WriteOnly);
        ok = ok && (jsonl ? writeJsonLines(out, events) : writeCsv(out, events));
        ok = ok && out.commit();
        if (ok)
            m_count->setText(tr("Exported %n packet(s) to %1", nullptr, int(events.size())).arg(path));
        else
            QMessageBox::warning(this, tr("Export packets"), tr("Could not write %1: %2").arg(path, out.errorString()));
    });
}

} // namespace sdrint::ui
