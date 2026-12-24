// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "pages/stations_page.h"

#include "adsb/aircraft_db.h"
#include "adsb/learned_db.h"
#include "app_context.h"
#include "widgets/map_view.h"
#include "widgets/window_combo.h"
#include "core/app_paths.h"
#include "helpers.h"
#include "models/entity_model.h"
#include "models/source_chips.h"
#include "pages/packet_list.h"
#include "services/aircraft_update.h"
#include "theme.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QPushButton>
#include <QShowEvent>
#include <QSplitter>
#include <QTabWidget>
#include <QTableView>
#include <QTimer>
#include <QVBoxLayout>

namespace sdrint::ui {

namespace {

QFrame* card(QWidget* parent)
{
    auto* f = new QFrame(parent);
    f->setProperty("card", true);
    return f;
}

QString dbSummary(const QJsonObject& i)
{
    const QLocale loc;
    QStringList parts;
    const QJsonObject faa = i.value(QStringLiteral("faa")).toObject();
    if (!faa.isEmpty())
        parts << QObject::tr("FAA registry built in: %1 US aircraft (%2)")
                     .arg(loc.toString(faa.value(QStringLiteral("count")).toInteger()),
                          faa.value(QStringLiteral("date")).toString());
    const QJsonObject w = i.value(QStringLiteral("world")).toObject();
    if (w.value(QStringLiteral("installed")).toBool())
        parts << QObject::tr("worldwide: %1 aircraft, %2 military (%3, %4)")
                     .arg(loc.toString(w.value(QStringLiteral("count")).toInteger()),
                          loc.toString(w.value(QStringLiteral("military")).toInteger()),
                          w.value(QStringLiteral("source")).toString(), w.value(QStringLiteral("date")).toString());
    else
        parts << QObject::tr("worldwide database not downloaded");
    const qint64 learned = i.value(QStringLiteral("learned")).toInteger();
    if (learned)
        parts << QObject::tr("%1 learned").arg(loc.toString(learned));
    return parts.join(QStringLiteral(" · "));
}

} // namespace

StationsPage::StationsPage(AppContext* ctx, QWidget* parent) : QWidget(parent), m_ctx(ctx)
{
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(16, 16, 16, 12);
    v->setSpacing(10);

    // aircraft lookup
    auto* lc = card(this);
    auto* lv = new QVBoxLayout(lc);
    lv->setContentsMargins(14, 10, 14, 10);
    auto* lh = new QHBoxLayout;
    lh->addWidget(heading(tr("Aircraft lookup"), lc));
    m_query = new QLineEdit(lc);
    m_query->setPlaceholderText(tr("Tail number (N172SP, G-EZWX) or ICAO hex"));
    m_query->setMaxLength(32);
    m_query->setClearButtonEnabled(true);
    m_query->setMinimumWidth(280);
    lh->addWidget(m_query);
    auto* go = new QPushButton(tr("Look up"), lc);
    go->setProperty("role", QStringLiteral("primary"));
    lh->addWidget(go);
    m_dbInfo = mutedLabel(QString(), lc);
    m_dbInfo->setWordWrap(true);
    lh->addWidget(m_dbInfo, 1);
    lv->addLayout(lh);
    m_results = new QWidget(lc);
    m_resultsBox = new QVBoxLayout(m_results);
    m_resultsBox->setContentsMargins(0, 4, 0, 0);
    m_results->hide();
    lv->addWidget(m_results);
    v->addWidget(lc);
    connect(go, &QPushButton::clicked, this, &StationsPage::lookup);
    connect(m_query, &QLineEdit::returnPressed, this, &StationsPage::lookup);
    connect(m_query, &QLineEdit::textChanged, this, [this](const QString& t) {
        if (t.isEmpty()) {
            m_lastQuery.clear();
            lookup();
        }
    });
    connect(ctx->aircraftDb(), &services::AircraftDbStore::updateFinished, this, &StationsPage::updateDbInfo);

    // two lists: every contact, and each time somebody talked on an analog channel
    auto* tabs = new QTabWidget(this);
    tabs->setDocumentMode(true);
    auto* all = new QWidget(tabs);
    auto* av = new QVBoxLayout(all);
    av->setContentsMargins(0, 8, 0, 0);
    av->setSpacing(10);
    tabs->addTab(all, tr("Contacts"));

    // tool bar
    auto* bar = new QHBoxLayout;
    bar->setSpacing(10);
    m_chips = new SourceChips(this);
    bar->addWidget(m_chips);
    bar->addStretch();
    bar->addWidget(mutedLabel(tr("Heard in"), this));
    bar->addWidget(new WindowCombo(ctx, this));   // the same as the map's
    av->addLayout(bar);
    bar = new QHBoxLayout;
    bar->setSpacing(10);
    m_text = new QLineEdit(this);
    m_text->setPlaceholderText(tr("Search call sign, ICAO, text…"));
    m_text->setClearButtonEnabled(true);
    m_text->setMinimumWidth(120);
    bar->addWidget(m_text, 1);
    m_position = new QCheckBox(tr("With position"), this);
    bar->addWidget(m_position);
    av->addLayout(bar);

    auto* tv = new QVBoxLayout;
    tv->setContentsMargins(0, 0, 0, 0);
    tv->setSpacing(6);

    m_model = new EntityTableModel(this);
    m_proxy = new EntityFilterProxy(this);
    m_proxy->setSourceModel(m_model);
    m_proxy->setSortRole(EntityTableModel::SortRole);
    m_proxy->setDynamicSortFilter(true);
    m_table = new QTableView(this);
    m_table->setModel(m_proxy);
    m_table->setSortingEnabled(true);
    m_table->sortByColumn(EntityTableModel::LastSeen, Qt::DescendingOrder);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setAlternatingRowColors(true);
    m_table->setShowGrid(false);
    m_table->setWordWrap(false);
    m_table->setContextMenuPolicy(Qt::CustomContextMenu);
    m_table->verticalHeader()->hide();
    m_table->verticalHeader()->setDefaultSectionSize(m_table->fontMetrics().height() + 8);
    QHeaderView* hh = m_table->horizontalHeader();
    hh->setHighlightSections(false);
    hh->setSectionResizeMode(QHeaderView::Interactive);
    hh->setSectionResizeMode(EntityTableModel::Summary, QHeaderView::Stretch);
    const int cw = m_table->fontMetrics().horizontalAdvance(QLatin1Char('0'));
    m_table->setColumnWidth(EntityTableModel::Source, cw * 15);   // "462.5625 MHz"
    m_table->setColumnWidth(EntityTableModel::Station, cw * 22);
    m_table->setColumnWidth(EntityTableModel::Packets, cw * 9);
    m_table->setColumnWidth(EntityTableModel::Altitude, cw * 8);
    m_table->setColumnWidth(EntityTableModel::Speed, cw * 7);
    m_table->setColumnWidth(EntityTableModel::Position, cw * 19);
    m_table->setColumnWidth(EntityTableModel::FirstSeen, cw * 20);
    m_table->setColumnWidth(EntityTableModel::LastSeen, cw * 12);
    m_table->setMinimumHeight(80);
    tv->addWidget(m_table, 1);
    m_count = mutedLabel(QString(), this);
    tv->addWidget(m_count);
    av->addLayout(tv, 1);

    auto* voice = new QWidget(tabs);
    auto* vv = new QVBoxLayout(voice);
    vv->setContentsMargins(0, 8, 0, 0);
    vv->setSpacing(6);
    auto* vbar = new QHBoxLayout;
    vbar->addWidget(mutedLabel(tr("Each time somebody talked on an analog channel that was listened to: on the Tuner, "
                                  "a frequency's tab, the scanlist or the sweep."),
                               voice),
                    1);
    vbar->addWidget(mutedLabel(tr("Heard in"), voice));
    vbar->addWidget(new WindowCombo(ctx, voice));
    vv->addLayout(vbar);
    m_voice = new PacketList(ctx, voice);
    m_voice->setTitle(tr("Analog voice"));
    vv->addWidget(m_voice, 1);
    tabs->addTab(voice, tr("Analog Voice"));
    v->addWidget(tabs, 1);
    auto voiceFilter = [this] {
        PacketList::Filter f;
        f.sources = EventFilter::Voice;
        f.windowMin = m_ctx->settings().mapWindowMin;
        m_voice->setFilter(f);
    };
    voiceFilter();
    connect(MapModel::of(ctx), &MapModel::windowChanged, this, voiceFilter);
    connect(m_voice, &PacketList::eventActivated, this, &StationsPage::eventActivated);
    connect(m_voice, &PacketList::showOnMap, this, &StationsPage::showOnMap);

    connect(m_table, &QTableView::activated, this,
            [this](const QModelIndex& i) { activateRow(m_proxy->mapToSource(i).row()); });
    connect(m_table, &QTableView::customContextMenuRequested, this, &StationsPage::contextMenu);
    connect(m_chips, &SourceChips::changed, this, [this] {
        m_proxy->setSources(m_chips->selected());
        updateCount();
    });
    connect(m_text, &QLineEdit::textChanged, this, [this](const QString& t) {
        m_proxy->setText(t);
        updateCount();
    });
    connect(m_position, &QCheckBox::toggled, this, [this](bool on) {
        m_proxy->setOnlyWithPosition(on);
        updateCount();
    });
    connect(MapModel::of(ctx), &MapModel::windowChanged, this, &StationsPage::reload);

    DatabaseService* db = ctx->engine()->db;
    connect(db, &DatabaseService::entitiesResult, this, [this](int id, const QList<EntityState>& list) {
        if (id != m_request)
            return;
        m_model->setEntities(list);
        updateCount();
    });
    connect(db, &DatabaseService::opened, this, [this](bool ok) {
        if (ok)
            reload();
    });
    m_refresh = new QTimer(this);
    connect(m_refresh, &QTimer::timeout, this, [this] {
        if (isVisible())
            reload();
        else
            m_model->refreshTimes();
    });
    m_refresh->start(5000);
    // new packets: refresh soon (at most every 2 s) while the page is shown
    m_soon = new QTimer(this);
    m_soon->setSingleShot(true);
    m_soon->setInterval(2000);
    connect(m_soon, &QTimer::timeout, this, &StationsPage::reload);
    connect(ctx->engine(), &Engine::eventDecoded, this, [this] {
        if (isVisible() && !m_soon->isActive())
            m_soon->start();
    });
    updateDbInfo();
    reload();
}

void StationsPage::showEvent(QShowEvent* e)
{
    QWidget::showEvent(e);
    reload();
    updateDbInfo();
}

void StationsPage::reload()
{
    m_request = m_ctx->engine()->db->requestEntities(qint64(m_ctx->settings().mapWindowMin) * 60000);
}

void StationsPage::updateCount()
{
    m_count->setText(tr("%n station(s)", nullptr, m_proxy->rowCount())
                     + tr(" · double-click one for all its details, right-click for more"));
}

void StationsPage::updateDbInfo()
{
    m_dbInfo->setText(tr("offline · %1").arg(dbSummary(m_ctx->aircraftDb()->info())));
}

void StationsPage::activateRow(int row)
{
    if (row < 0 || row >= m_model->rowCount())
        return;
    emit showDetails(m_model->entityAt(row));
}

void StationsPage::contextMenu(const QPoint& pos)
{
    const QModelIndex i = m_table->indexAt(pos);
    if (!i.isValid())
        return;
    const EntityState e = m_model->entityAt(m_proxy->mapToSource(i).row());
    QMenu menu(this);
    menu.addAction(tr("Details…"), this, [this, e] { emit showDetails(e); });
    QAction* map = menu.addAction(tr("Show on map"));
    map->setEnabled(e.lat && e.lon);
    connect(map, &QAction::triggered, this, [this, e] { emit showOnMap(e.source, e.sourceId, *e.lat, *e.lon); });
    menu.addAction(tr("Show packets"), this, [this, e] { emit showPackets(e.source, e.sourceId, e.name); });
    if (e.source == kSourceAdsb)
        menu.addAction(tr("Look up aircraft"), this, [this, e] {
            m_query->setText(e.sourceId);
            lookup();
        });
    menu.addSeparator();
    menu.addAction(tr("Copy ID"), this, [e] { QApplication::clipboard()->setText(e.sourceId); });
    menu.addAction(tr("Copy row"), this, [this, i] {
        QStringList cells;
        for (int c = 0; c < m_proxy->columnCount(); ++c)
            cells << m_proxy->index(i.row(), c).data().toString();
        QApplication::clipboard()->setText(cells.join(QLatin1Char('\t')));
    });
    menu.exec(m_table->viewport()->mapToGlobal(pos));
}

void StationsPage::lookup()
{
    while (QLayoutItem* it = m_resultsBox->takeAt(0)) {
        delete it->widget();
        delete it->layout();
        delete it;
    }
    const QString q = m_query->text().trimmed().left(32);
    m_lastQuery = q;
    updateDbInfo();
    if (q.isEmpty()) {
        m_results->hide();
        return;
    }
    m_results->show();
    const ThemeColors& t = theme();
    const QList<adsb::AircraftMatch> matches = adsb::findAircraft(q);
    if (matches.isEmpty()) {
        auto* l = mutedLabel(tr("Nothing found for “%1”. US N-numbers are in the built-in FAA registry; for other "
                                "countries, download the worldwide database in Settings → Aircraft database.")
                                 .arg(q),
                             m_results);
        l->setWordWrap(true);
        m_resultsBox->addWidget(l);
        return;
    }
    for (const adsb::AircraftMatch& m : matches) {
        const QString hex = QStringLiteral("%1").arg(m.icao, 6, 16, QLatin1Char('0')).toUpper();
        auto* box = new QFrame(m_results);
        box->setStyleSheet(QStringLiteral("QFrame#acCard { border-top: 1px solid %1; }").arg(t.border.name()));
        box->setObjectName(QStringLiteral("acCard"));
        auto* bv = new QVBoxLayout(box);
        bv->setContentsMargins(0, 8, 0, 4);
        auto* title = new QHBoxLayout;
        QString reg, name;
        if (m.info) {
            reg = m.info->registration.isEmpty() ? hex : m.info->registration;
            name = m.info->aircraft();
            if (name.isEmpty())
                name = tr("type unknown");
        } else {
            reg = adsb::nNumberFromIcao(m.icao);
        }
        auto* regL = new QLabel(QStringLiteral("<b>%1</b>").arg(reg.toHtmlEscaped()), box);
        QFont big = regL->font();
        big.setPointSizeF(big.pointSizeF() * 1.15);
        regL->setFont(big);
        title->addWidget(regL);
        if (!name.isEmpty())
            title->addWidget(new QLabel(name, box));
        if (m.info && m.info->military) {
            auto* mil = new QLabel(QStringLiteral("MIL"), box);
            mil->setStyleSheet(QStringLiteral("color: %1; border: 1px solid %1; border-radius: 4px; padding: 0 5px; "
                                              "font-weight: 600;")
                                   .arg(t.bad.name()));
            title->addWidget(mil);
        }
        title->addStretch();
        bv->addLayout(title);

        if (!m.info) {
            auto* note = mutedLabel(tr("A valid US N-number, but not in the FAA registry copy (unassigned, reserved or "
                                       "deregistered). ICAO address %1.")
                                        .arg(hex),
                                    box);
            note->setWordWrap(true);
            bv->addWidget(note);
        } else {
            const adsb::AircraftInfo& a = *m.info;
            auto* form = new QFormLayout;
            form->setHorizontalSpacing(16);
            form->setVerticalSpacing(2);
            auto add = [&](const QString& k, const QString& val) {
                if (val.isEmpty())
                    return;
                auto* key = mutedLabel(k, box);
                auto* vl = new QLabel(val, box);
                vl->setTextInteractionFlags(Qt::TextSelectableByMouse);
                form->addRow(key, vl);
            };
            add(tr("Type"), adsb::faaTypeName(a.faaType));
            add(tr("Type code"), a.typeCode);
            const QString engine = a.engineType >= 0 ? adsb::faaEngineName(a.engineType) : QString();
            add(tr("Engines"), a.engines ? QStringLiteral("%1 × %2").arg(a.engines).arg(engine.isEmpty() ? tr("engine") : engine)
                                         : engine);
            add(tr("Seats"), a.seats ? QString::number(a.seats) : QString());
            add(tr("Year built"), a.year ? QString::number(a.year) : QString());
            add(tr("Owner"), a.owner);
            add(tr("ICAO address"), hex);
            add(tr("Source"), a.source);
            bv->addLayout(form);
        }

        auto* actions = new QHBoxLayout;
        const EntityState* seen = m_model->find(kSourceAdsb, hex);
        actions->addWidget(mutedLabel(seen ? tr("Heard here, last %1").arg(fmtDateTime(seen->lastSeenMs))
                                           : tr("Not heard in the selected time window"),
                                      box));
        actions->addStretch();
        if (seen) {
            auto* pk = new QPushButton(tr("Packets"), box);
            connect(pk, &QPushButton::clicked, this, [this, hex] { emit showPackets(kSourceAdsb, hex, QString()); });
            actions->addWidget(pk);
            if (seen->lat && seen->lon) {
                const double lat = *seen->lat, lon = *seen->lon;
                auto* mp = new QPushButton(tr("Map"), box);
                connect(mp, &QPushButton::clicked, this, [this, hex, lat, lon] { emit showOnMap(kSourceAdsb, hex, lat, lon); });
                actions->addWidget(mp);
            }
        }
        bv->addLayout(actions);
        m_resultsBox->addWidget(box);
    }
}

} // namespace sdrint::ui
