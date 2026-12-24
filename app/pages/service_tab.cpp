// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "pages/service_tab.h"

#include "app_context.h"
#include "helpers.h"
#include "models/entity_model.h"
#include "lora/meshtastic.h"
#include "models/event_model.h"
#include "radio/classifier.h"
#include "theme.h"
#include "widgets/dongle_picker.h"
#include "widgets/meter.h"
#include "widgets/spectrum_view.h"

#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSplitter>
#include <QTabWidget>
#include <QTableView>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <iterator>

namespace sdrint::ui {

namespace {

const double kSpans[] = {25e3, 50e3, 100e3, 200e3, 500e3, 1e6};   // and everything

QTableView* tableFor(QAbstractItemModel* model, int stretch)
{
    auto* t = new QTableView;
    t->setModel(model);
    t->setSelectionBehavior(QAbstractItemView::SelectRows);
    t->setSelectionMode(QAbstractItemView::SingleSelection);
    t->setEditTriggers(QAbstractItemView::NoEditTriggers);
    t->setAlternatingRowColors(true);
    t->setShowGrid(false);
    t->setWordWrap(false);
    t->verticalHeader()->hide();
    t->verticalHeader()->setDefaultSectionSize(t->fontMetrics().height() + 8);
    t->horizontalHeader()->setHighlightSections(false);
    t->horizontalHeader()->setSectionResizeMode(stretch, QHeaderView::Stretch);
    return t;
}

// a text someone wrote
bool isMessage(const Event& e)
{
    const QString type = e.payload.value(QStringLiteral("type")).toString(), port = e.payload.value(QStringLiteral("port")).toString();
    return type == QLatin1String("message") || port.startsWith(QLatin1String("text")) || e.payload.contains(QStringLiteral("text"));
}

} // namespace

ServiceTab::ServiceTab(AppContext* ctx, const QString& source, QWidget* parent) : QWidget(parent), m_ctx(ctx), m_source(source)
{
    Engine* e = ctx->engine();
    MonitorController* c = e->controller;
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(14, 10, 14, 8);
    v->setSpacing(8);
    auto* head = new QHBoxLayout;
    head->setSpacing(10);
    auto* name = new QLabel(QStringLiteral("%1  %2").arg(sourceName(source), fmtMHz(e->targetHz(source), 4)), this);
    QFont big = name->font();
    big.setPointSizeF(big.pointSizeF() * 1.6);
    big.setBold(true);
    name->setFont(big);
    name->setStyleSheet(QStringLiteral("color: %1").arg(theme().source(source).name()));
    head->addWidget(name);
    head->addStretch();
    m_stats = mutedLabel(QString(), this);
    m_meter = new Meter(this);
    m_meter->setFixedWidth(140);
    m_state = new QLabel(this);
    m_state->setWordWrap(true);
    m_dongle = new DonglePicker(ctx, this);
    connect(m_dongle, &DonglePicker::picked, this, [this](const QString& id) { chooseDevice(id); });
    head->addWidget(m_dongle);
    m_solo = new QPushButton(tr("Solo"), this);
    m_solo->setToolTip(tr("Only this receiver on its dongle"));
    m_main = new QPushButton(this);
    head->addWidget(m_solo);
    head->addWidget(m_main);
    v->addLayout(head);
    auto* under = new QHBoxLayout;
    under->addWidget(m_state);
    under->addWidget(m_meter);
    under->addWidget(m_stats, 1);
    m_back = new QPushButton(this);
    m_back->setToolTip(tr("Return to the frequency from before you clicked in the spectrum"));
    m_back->hide();
    connect(m_back, &QPushButton::clicked, this, [this] { tune(m_backHz); });
    under->addWidget(m_back);
    for (const auto& [text, step] : {std::pair{QStringLiteral("−"), -1}, std::pair{QStringLiteral("+"), 1}}) {
        auto* b = new QToolButton(this);
        b->setText(text);
        b->setToolTip(tr("Zoom around the frequency tuned to (the mouse wheel zooms where the mouse is)"));
        connect(b, &QToolButton::clicked, this, [this, s = step] { zoomAt(s, m_ctx->engine()->targetHz(m_source), 0.5); });
        under->addWidget(b);
    }
    m_zoomText = mutedLabel(QString(), this);
    under->addWidget(m_zoomText);
    v->addLayout(under);
    m_error = new QLabel(this);
    m_error->setWordWrap(true);
    m_error->hide();
    v->addWidget(m_error);
    connect(ctx, &AppContext::settingsApplied, this, [this, name] {
        name->setText(QStringLiteral("%1  %2").arg(sourceName(m_source), fmtMHz(m_ctx->engine()->targetHz(m_source), 4)));
        updateSpectrum();
    });

    auto* split = new QSplitter(Qt::Vertical, this);
    split->setChildrenCollapsible(false);
    m_spec = new SpectrumView(source, split);
    m_spec->setWaterfall(true);
    m_spec->setToolTip(tunable() ? tr("Click to tune there, Ctrl+click to open a signal in a new tab, wheel to zoom")
                                 : tr("Wheel to zoom, Ctrl+click to open a signal in a new tab. ADS-B is always on 1090 MHz."));
    connect(m_spec, &SpectrumView::zoomed, this, [this](int steps, double hz, double across) {
        if (hz > 0)
            zoomAt(steps, hz, across);
    });
    connect(m_spec, &SpectrumView::clicked, this, [this](double hz, double hzPerPixel) {
        if (tunable())
            tune(channelNear(hz, hzPerPixel));
    });
    connect(m_spec, &SpectrumView::ctrlClicked, this, [this](double hz) {
        const double f = radio::snapFrequency(hz, 12500);
        if (radio::validFrequency(f))
            emit openSignal(f, radio::guessMode(f));
    });
    split->addWidget(m_spec);
    auto* views = new QTabWidget(split);
    split->addWidget(views);
    split->setStretchFactor(0, 2);
    split->setStretchFactor(1, 3);
    v->addWidget(split, 1);

    m_model = new EntityTableModel(this);
    m_proxy = new EntityFilterProxy(this);
    m_proxy->setSourceModel(m_model);
    m_proxy->setSortRole(EntityTableModel::SortRole);
    m_proxy->setSources({eventSourceOf(source)});
    auto* who = tableFor(m_proxy, EntityTableModel::Summary);
    who->setSortingEnabled(true);
    who->sortByColumn(EntityTableModel::LastSeen, Qt::DescendingOrder);
    who->hideColumn(EntityTableModel::Source);
    who->hideColumn(EntityTableModel::FirstSeen);
    if (source != kSourceAdsb)
        who->hideColumn(EntityTableModel::Altitude);
    who->setColumnWidth(EntityTableModel::Station, who->fontMetrics().averageCharWidth() * 26);
    m_packets = new EventTableModel(this);
    m_messages = new EventTableModel(this);
    auto* packets = tableFor(m_packets, EventTableModel::Summary);
    auto* messages = tableFor(m_messages, EventTableModel::Summary);
    for (QTableView* t : {packets, messages}) {
        t->hideColumn(EventTableModel::Source);
        t->hideColumn(EventTableModel::Freq);
        t->setColumnWidth(EventTableModel::Time, t->fontMetrics().averageCharWidth() * 24);
        t->setColumnWidth(EventTableModel::Station, t->fontMetrics().averageCharWidth() * 20);
        if (source != kSourceAdsb)
            t->hideColumn(EventTableModel::Altitude);
    }
    messages->hideColumn(EventTableModel::Speed);
    auto* whoBox = new QWidget;
    auto* wv = new QVBoxLayout(whoBox);
    wv->setContentsMargins(0, 4, 0, 0);
    auto* filter = new QLineEdit;
    filter->setPlaceholderText(tr("Filter…"));
    filter->setClearButtonEnabled(true);
    wv->addWidget(filter);
    wv->addWidget(who);
    connect(filter, &QLineEdit::textChanged, m_proxy, &EntityFilterProxy::setText);
    views->addTab(whoBox, eventSourceOf(source) == kSourceAdsb ? tr("Aircraft") : source == kSourceAprs ? tr("Stations") : source == kSourceIsm ? tr("Sensors") : tr("Nodes"));
    if (source == kSourceAprs || source == kSourceMesh)
        views->addTab(messages, tr("Messages"));
    else
        messages->setParent(this), messages->hide();
    views->addTab(packets, tr("Packets"));

    connect(who, &QTableView::activated, this, [this](const QModelIndex& i) {
        const EntityState& s = m_model->entityAt(m_proxy->mapToSource(i).row());
        if (s.lat && s.lon)
            emit showOnMap(s.source, s.sourceId, *s.lat, *s.lon);
    });
    connect(packets, &QTableView::activated, this, [this](const QModelIndex& i) { emit eventActivated(m_packets->eventAt(i.row())); });
    connect(messages, &QTableView::activated, this, [this](const QModelIndex& i) { emit eventActivated(m_messages->eventAt(i.row())); });
    connect(m_solo, &QPushButton::clicked, this, [c, source] { c->monitor(source); });
    connect(m_main, &QPushButton::clicked, this, [c, source] {
        const SourceStatus st = c->status(source);
        if (st.canResume && !c->isSelected(source))
            c->resume(source);
        else if (c->isSelected(source))
            c->stop(source);
        else
            c->start(source);
    });
    connect(c, &MonitorController::changed, this, &ServiceTab::refresh);
    connect(e->bus, &dsp::SpectrumBus::rowReady, this, [this](const dsp::SpectrumRow& row) {
        if (row.source == m_source && isVisible()) {
            m_spec->push(row);
        }
    });
    connect(e, &Engine::eventDecoded, this, &ServiceTab::onEvent);
    connect(e->db, &DatabaseService::entitiesResult, this, [this](int id, const QList<EntityState>& list) {
        if (id == m_request)
            m_model->setEntities(list);
    });
    connect(e->db, &DatabaseService::eventsResult, this, [this](int id, const QList<Event>& list) {
        if (id != m_eventsRequest)
            return;
        m_packets->setEvents(list);
        QList<Event> msgs;
        for (const Event& x : list)
            if (isMessage(x))
                msgs.append(x);
        m_messages->setEvents(msgs);
    });
    m_soon = new QTimer(this);
    m_soon->setSingleShot(true);
    m_soon->setInterval(2000);
    connect(m_soon, &QTimer::timeout, this, &ServiceTab::reload);
    auto* t = new QTimer(this);
    connect(t, &QTimer::timeout, this, &ServiceTab::refresh);
    t->start(500);
    EventFilter f;
    f.sources = sourceBit(eventSourceOf(source));
    if (eventSourceOf(source) != source)
        f.text = sourceName(source) + QStringLiteral(" · ");   // its summaries start so
    f.windowMs = 24LL * 3600 * 1000;
    f.limit = 1000;
    m_eventsRequest = e->db->requestEvents(f);
    reload();
    refresh();
    updateSpectrum();
}

QString ServiceTab::chosenDevice(AppContext* ctx, const QString& source)
{
    AppSettings& s = ctx->settings();
    return source == kSourceAprs ? s.aprsDeviceId : source == kSourceAdsb ? s.adsbDeviceId
           : source == kSourceMesh ? s.meshDeviceId : s.radio(source).deviceId;
}

void ServiceTab::chooseDevice(AppContext* ctx, const QString& source, const QString& id)
{
    AppSettings& s = ctx->settings();
    QString& field = source == kSourceAprs ? s.aprsDeviceId : source == kSourceAdsb ? s.adsbDeviceId
                     : source == kSourceMesh ? s.meshDeviceId : s.radio(source).deviceId;
    if (field == id)
        return;
    field = id;
    MonitorController* c = ctx->engine()->controller;
    const bool on = c->isSelected(source);
    if (on)
        c->stop(source);   // it keeps its dongle while it runs
    ctx->settingsChanged();
    if (on)
        QTimer::singleShot(300, c, [c, source] { c->start(source); });
}

bool ServiceTab::tunable() const { return m_source != kSourceAdsb && m_source != kSourceUat && m_source != kSourceVdl2; }

// The channel meant by a click: LoRa needs its middle to within a fraction of
// the width, which is hard to hit with the mouse.
double ServiceTab::channelNear(double hz, double hzPerPixel) const
{
    if (m_source == kSourceMesh) {
        const auto p = lora::meshPreset(m_ctx->settings().meshPreset);
        const double bw = p ? p->bandwidth : 250000, lo = 902e6, hi = 928e6;
        if (hz >= lo && hz < hi)   // Meshtastic's slots in the US band
            return lo + bw / 2 + std::clamp(std::floor((hz - lo) / bw), 0.0, std::floor((hi - lo) / bw) - 1) * bw;
    }
    const bool lora = m_source != kSourceAprs;
    const double channel = lora ? std::round(hz / 25e3) * 25e3 : radio::snapFrequency(hz, 12500);
    const double step = lora ? 1000 : 100;
    return std::fabs(channel - hz) <= 3 * hzPerPixel ? channel : std::round(hz / step) * step;
}

// The same setting as in Settings; a running receiver moves there.
void ServiceTab::tune(double hz)
{
    const double now = m_ctx->engine()->targetHz(m_source);
    if (!tunable() || !radio::validFrequency(hz) || std::fabs(hz - now) < 1)
        return;
    AppSettings& s = m_ctx->settings();
    if (m_source == kSourceAprs)
        s.aprsFreqHz = hz;
    else if (m_source == kSourceMesh)
        s.meshFreqHz = hz;
    else
        s.radio(m_source).freqsHz = {hz};
    if (m_backHz <= 0)
        m_backHz = now;
    m_ctx->settingsChanged();
    m_ctx->engine()->controller->restart(m_source);
    if (m_span > 0)
        zoomAt(0, hz, 0.5);
}

void ServiceTab::zoomAt(int steps, double hz, double across)
{
    const double full = m_spec->fullSpan();
    if (full <= 0)
        return;   // nothing received yet
    int n = 0;   // the spans that are narrower than everything
    while (n < int(std::size(kSpans)) && kSpans[n] < full)
        ++n;
    int i = 0;
    while (i < n && (m_span <= 0 || kSpans[i] < m_span))
        ++i;
    i = std::clamp(i - steps, 0, n);
    m_span = i < n ? kSpans[i] : 0;
    if (m_span > 0)
        m_spec->setView(hz - (across - 0.5) * m_span, m_span);
    else
        m_spec->setView(0, 0);
    updateSpectrum();
}

void ServiceTab::updateSpectrum()
{
    const AppSettings& s = m_ctx->settings();
    const double hz = m_ctx->engine()->targetHz(m_source);
    m_spec->setTargetHz(hz);
    double width = 0;
    if (m_source == kSourceAprs)
        width = 2 * radio::halfBandwidthHz(radio::Mode::Nfm);
    else if (m_source == kSourceMeshcore)
        width = s.meshcoreBwHz;
    else if (const auto p = m_source == kSourceMesh ? lora::meshPreset(s.meshPreset) : std::nullopt)
        width = p->bandwidth;
    m_spec->setBandwidth(width);
    const double span = m_span > 0 ? m_span : m_spec->fullSpan();
    m_zoomText->setText(span <= 0 ? QString() : span >= 1e6 ? tr("%1 MHz").arg(span / 1e6, 0, 'f', 0) : tr("%1 kHz").arg(span / 1e3, 0, 'f', 0));
    m_back->setVisible(m_backHz > 0 && std::fabs(m_backHz - hz) >= 1);
    if (m_backHz > 0)
        m_back->setText(tr("Back to %1").arg(fmtMHz(m_backHz, 4)));
}

void ServiceTab::reload()
{
    m_request = m_ctx->engine()->db->requestEntities(24LL * 3600 * 1000);
}

void ServiceTab::onEvent(const Event& e)
{
    if (receiverOf(e) != m_source)
        return;
    m_spec->pulse();
    m_packets->prependEvents({e});
    if (isMessage(e))
        m_messages->prependEvents({e});
    if (!m_soon->isActive())
        m_soon->start();
}

QString ServiceTab::title() const { return sourceName(m_source); }

QColor ServiceTab::stateColor() const
{
    MonitorController* c = m_ctx->engine()->controller;
    const ThemeColors& t = theme();
    switch (c->status(m_source).state) {
    case device::OwnerState::Running: return t.ok;
    case device::OwnerState::Error: return t.bad;
    case device::OwnerState::Stopped: return c->isWaiting(m_source) ? t.info : t.muted;
    default: return t.warn;
    }
}

void ServiceTab::refresh()
{
    if (!isVisible())
        return;
    Engine* e = m_ctx->engine();
    MonitorController* c = e->controller;
    const SourceStatus st = c->status(m_source);
    const CollectorStats cs = c->collector(m_source)->stats();
    const bool selected = c->isSelected(m_source), active = c->isActive(m_source), paused = e->radio->pausedSources().contains(m_source);
    m_dongle->refresh(chosenDevice(), active ? st.deviceId : QString());
    updateSpectrum();
    const ThemeColors& t = theme();
    using device::OwnerState;
    const QString text = st.state == OwnerState::Running ? tr("On air")
                         : st.state == OwnerState::Error ? tr("Error")
                         : paused                        ? tr("Paused: the dongle is used for a signal or sweep")
                         : c->isWaiting(m_source)        ? tr("Waiting for its turn")
                         : st.state == OwnerState::Stopped ? tr("Stopped")
                                                           : tr("Starting…");
    m_state->setText(QStringLiteral("<span style='color:%1'>●</span> %2").arg(stateColor().name(), text));
    m_stats->setText(tr("%1 packets · %2 bad%3").arg(fmtCount(qint64(cs.validPackets)), fmtCount(qint64(cs.badCrc)),
                                                     cs.lastEventMs ? tr(" · last %1").arg(fmtAgo(cs.lastEventMs, nowUtcMs())) : QString()));
    m_meter->set(active && std::isfinite(cs.levelDbfs) ? (cs.levelDbfs + 60) / 60 : 0, -1, t.source(m_source));
    m_main->setText(selected ? tr("Stop") : st.canResume ? tr("Resume") : tr("Start"));
    setStyleProperty(m_main, "role", selected ? QStringLiteral("danger") : QStringLiteral("primary"));
    m_main->setEnabled(selected || c->dongleCount() > 0);
    m_solo->setEnabled(c->dongleCount() > 0);
    const bool err = st.state == OwnerState::Error && !st.message.isEmpty();
    m_error->setVisible(err);
    if (err) {
        m_error->setText(st.message);
        setStyleSheetIfChanged(m_error, QStringLiteral("color: %1").arg(t.bad.name()));
    }
}

} // namespace sdrint::ui
