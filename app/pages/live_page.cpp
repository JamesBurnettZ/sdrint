// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "pages/live_page.h"

#include "app_context.h"
#include "core/export.h"
#include "helpers.h"
#include "models/event_model.h"
#include "models/source_chips.h"
#include "widgets/map_view.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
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

LivePage::LivePage(AppContext* ctx, QWidget* parent) : QWidget(parent), m_ctx(ctx)
{
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(16, 16, 16, 12);
    v->setSpacing(10);

    auto* bar = new QHBoxLayout;
    bar->setSpacing(10);
    m_chips = new SourceChips(this);
    bar->addWidget(m_chips);
    bar->addStretch();
    m_window = new QComboBox(this);
    bar->addWidget(m_window);
    v->addLayout(bar);
    bar = new QHBoxLayout;
    bar->setSpacing(10);
    m_text = new QLineEdit(this);
    m_text->setPlaceholderText(tr("Search call sign, ICAO, text…"));
    m_text->setClearButtonEnabled(true);
    m_text->setMinimumWidth(120);
    bar->addWidget(m_text, 1);
    m_window->addItem(tr("All time"), 0);
    m_window->addItem(tr("Last 15 min"), 15);
    m_window->addItem(tr("Last hour"), 60);
    m_window->addItem(tr("Last 6 hours"), 360);
    m_window->addItem(tr("Last 24 hours"), 1440);
    m_position = new QCheckBox(tr("With position"), this);
    bar->addWidget(m_position);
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
    connect(m_flush, &QTimer::timeout, this, &LivePage::flushPending);
    m_textDelay = new QTimer(this);
    m_textDelay->setSingleShot(true);
    m_textDelay->setInterval(300);
    connect(m_textDelay, &QTimer::timeout, this, &LivePage::reload);

    connect(m_chips, &SourceChips::changed, this, &LivePage::reload);
    connect(m_text, &QLineEdit::textChanged, m_textDelay, qOverload<>(&QTimer::start));
    connect(m_window, &QComboBox::currentIndexChanged, this, &LivePage::reload);
    connect(m_position, &QCheckBox::toggled, this, &LivePage::reload);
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
    connect(ctx->engine(), &Engine::eventDecoded, this, &LivePage::onEvent);
    reload();
}

void LivePage::setSearchText(const QString& text)
{
    m_text->setText(text);
    m_textDelay->stop();
    reload();
}

EventFilter LivePage::currentFilter() const
{
    EventFilter f;
    f.sources = m_chips->sourceBits();
    f.text = m_text->text().trimmed().left(200);
    f.windowMs = qint64(m_window->currentData().toInt()) * 60000;
    f.sinceMs = m_clearedMs;
    f.onlyWithPosition = m_position->isChecked();
    f.limit = kLoadRows;
    return f;
}

void LivePage::reload()
{
    m_pending.clear();
    m_loading = true;
    m_request = m_ctx->engine()->db->requestEvents(currentFilter());
    updateCount();
}

void LivePage::onEvent(const Event& e)
{
    if (m_pause->isChecked() && !m_loading)
        return;
    if (!currentFilter().matches(e, nowUtcMs()))
        return;
    m_pending.append(e);
    if (!m_loading && !m_flush->isActive())
        m_flush->start();
}

void LivePage::flushPending()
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

void LivePage::updateCount()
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

void LivePage::exportEvents(bool jsonl)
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
