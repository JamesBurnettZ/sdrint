// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "pages/lora_page.h"

#include "app_context.h"
#include "collectors/lora_collector.h"
#include "helpers.h"
#include "models/event_model.h"
#include "radio/lora_scan.h"
#include "theme.h"
#include "widgets/dongle_picker.h"
#include "widgets/meter.h"
#include "widgets/spectrum_view.h"

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QShortcut>
#include <QSplitter>
#include <QTabWidget>
#include <QTableView>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <cmath>

namespace sdrint::ui {

namespace {

const QString kLora = QStringLiteral("lora");
constexpr double kHalf = LoraCollector::kStepHz / 2;   // what is clean on each side

QTableWidget* table(const QStringList& headers, int stretch)
{
    auto* t = new QTableWidget(0, int(headers.size()));
    t->setHorizontalHeaderLabels(headers);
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
    t->setSortingEnabled(true);
    return t;
}

// the row whose first cell holds key, made when there is none
int rowFor(QTableWidget* t, const QString& key)
{
    for (int r = 0; r < t->rowCount(); ++r)
        if (t->item(r, 0) && t->item(r, 0)->data(Qt::UserRole).toString() == key)
            return r;
    const int r = t->rowCount();
    t->insertRow(r);
    for (int c = 0; c < t->columnCount(); ++c)
        t->setItem(r, c, new QTableWidgetItem);
    t->item(r, 0)->setData(Qt::UserRole, key);
    return r;
}

void put(QTableWidget* t, int r, int c, const QVariant& shown, const QVariant& sortBy = {})
{
    QTableWidgetItem* it = t->item(r, c);
    it->setData(Qt::DisplayRole, shown);
    if (sortBy.isValid())
        it->setData(Qt::UserRole + 1, sortBy);
}

QString setting(int sf, double bwHz) { return QStringLiteral("SF%1 · %2 kHz").arg(sf).arg(bwHz / 1e3); }

enum WhoCol { WNetwork, WWho, WFreq, WSetting, WPackets, WRssi, WSnr, WLast, WWhat, WCount };
enum ChanCol { CFreq, CSetting, CLikely, CHeard, CSnr, CLast, CCount };

} // namespace

const QList<LoraPage::Band>& LoraPage::bands()
{
    static const QList<Band> b{{QStringLiteral("902–928 MHz (Americas)"), 902e6, 928e6},
                               {QStringLiteral("863–870 MHz (Europe)"), 863e6, 870e6},
                               {QStringLiteral("433 MHz"), 433.05e6, 434.79e6}};
    return b;
}

int LoraPage::bandOf(double hz) const
{
    for (int i = 0; i < bands().size(); ++i)
        if (hz >= bands()[i].lo && hz <= bands()[i].hi)
            return i;
    return -1;
}

double LoraPage::clampToBand(double c, int band) const
{
    if (band < 0)
        return c;
    const Band& b = bands()[band];
    if (b.hi - b.lo <= 2 * kHalf)
        return (b.lo + b.hi) / 2;
    return std::clamp(c, b.lo + kHalf, b.hi - kHalf);
}

LoraPage::LoraPage(AppContext* ctx, QWidget* parent) : QWidget(parent), m_ctx(ctx)
{
    Engine* e = ctx->engine();
    MonitorController* c = e->controller;
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(14, 10, 14, 8);
    v->setSpacing(8);

    // the title, where, and Start
    auto* head = new QHBoxLayout;
    head->setSpacing(10);
    auto* name = new QLabel(tr("LoRa"), this);
    QFont big = name->font();
    big.setPointSizeF(big.pointSizeF() * 1.6);
    big.setBold(true);
    name->setFont(big);
    name->setStyleSheet(QStringLiteral("color: %1").arg(theme().source(kLora).name()));
    head->addWidget(name);
    m_window = new QLabel(this);
    QFont mid = m_window->font();
    mid.setPointSizeF(mid.pointSizeF() * 1.2);
    m_window->setFont(mid);
    head->addWidget(m_window);
    head->addStretch();
    m_dongle = new DonglePicker(ctx, this);
    connect(m_dongle, &DonglePicker::picked, this, [this](const QString& id) {
        AppSettings& s = m_ctx->settings();
        if (s.loraDeviceId == id)
            return;
        s.loraDeviceId = id;
        MonitorController* mc = m_ctx->engine()->controller;
        const bool on = mc->isSelected(kLora);
        if (on)
            mc->stop(kLora);
        m_ctx->settingsChanged();
        if (on)
            QTimer::singleShot(300, mc, [mc] { mc->start(kLora); });
    });
    head->addWidget(m_dongle);
    m_main = new QPushButton(this);
    head->addWidget(m_main);
    v->addLayout(head);

    // moving about the band
    auto* nav = new QHBoxLayout;
    nav->setSpacing(8);
    m_band = new QComboBox(this);
    for (const Band& b : bands())
        m_band->addItem(b.name);
    m_band->setToolTip(tr("The LoRa band to listen in"));
    nav->addWidget(m_band);
    m_down = new QPushButton(tr("◀  −1.8 MHz"), this);
    m_down->setToolTip(tr("1.8 MHz down the band (Ctrl+Left)"));
    m_up = new QPushButton(tr("+1.8 MHz  ▶"), this);
    m_up->setToolTip(tr("1.8 MHz up the band (Ctrl+Right)"));
    m_center = new QDoubleSpinBox(this);
    m_center->setRange(24, 1766);
    m_center->setDecimals(3);
    m_center->setSingleStep(0.1);
    m_center->setSuffix(tr(" MHz"));
    m_center->setKeyboardTracking(false);
    m_center->setToolTip(tr("The middle of the 2 MHz listened to"));
    nav->addWidget(m_down);
    nav->addWidget(m_center);
    nav->addWidget(m_up);
    nav->addSpacing(12);
    m_state = new QLabel(this);
    nav->addWidget(m_state);
    m_meter = new Meter(this);
    m_meter->setFixedWidth(120);
    nav->addWidget(m_meter);
    m_stats = mutedLabel(QString(), this);
    nav->addWidget(m_stats, 1);
    v->addLayout(nav);
    connect(m_down, &QPushButton::clicked, this, [this] { step(-1); });
    connect(m_up, &QPushButton::clicked, this, [this] { step(1); });
    auto* left = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Left), this, [this] { step(-1); });
    auto* right = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Right), this, [this] { step(1); });
    left->setContext(Qt::WidgetWithChildrenShortcut);
    right->setContext(Qt::WidgetWithChildrenShortcut);
    connect(m_center, &QDoubleSpinBox::valueChanged, this, [this](double mhz) { tune(mhz * 1e6); });
    connect(m_band, &QComboBox::activated, this, [this](int i) {
        const Band& b = bands()[i];
        tune(clampToBand(b.lo + kHalf, i));
    });

    m_error = new QLabel(this);
    m_error->setWordWrap(true);
    m_error->hide();
    v->addWidget(m_error);

    auto* split = new QSplitter(Qt::Vertical, this);
    split->setChildrenCollapsible(false);
    m_spec = new SpectrumView(kLora, split);
    m_spec->setWaterfall(true);
    m_spec->setToolTip(tr("Click to move the 2 MHz so it is in the middle; the shaded part is what is searched clean"));
    connect(m_spec, &SpectrumView::clicked, this, [this](double hz, double) {
        if (hz > 0)
            tune(std::round(hz / 25e3) * 25e3);
    });
    split->addWidget(m_spec);
    auto* views = new QTabWidget(split);
    split->addWidget(views);
    split->setStretchFactor(0, 3);
    split->setStretchFactor(1, 2);
    v->addWidget(split, 1);

    m_who = table({tr("Network"), tr("Who"), tr("Frequency"), tr("Setting"), tr("Packets"), tr("RSSI"), tr("SNR"), tr("Last heard"), tr("Last packet")}, WWhat);
    m_chans = table({tr("Frequency"), tr("Setting"), tr("Likely"), tr("Heard"), tr("SNR"), tr("Last heard")}, CLikely);
    m_who->setToolTip(tr("Who sent: Meshtastic and MeshCore nodes, LoRaWAN devices, and others by their channel"));
    m_chans->setToolTip(tr("Every LoRa transmission found, at any setting, decoded or not"));
    m_packets = new EventTableModel(this);
    auto* packets = new QTableView;
    packets->setModel(m_packets);
    packets->setSelectionBehavior(QAbstractItemView::SelectRows);
    packets->setEditTriggers(QAbstractItemView::NoEditTriggers);
    packets->setAlternatingRowColors(true);
    packets->setShowGrid(false);
    packets->setWordWrap(false);
    packets->verticalHeader()->hide();
    packets->verticalHeader()->setDefaultSectionSize(packets->fontMetrics().height() + 8);
    packets->horizontalHeader()->setSectionResizeMode(EventTableModel::Summary, QHeaderView::Stretch);
    packets->hideColumn(EventTableModel::Altitude);
    packets->hideColumn(EventTableModel::Speed);
    packets->setColumnWidth(EventTableModel::Time, packets->fontMetrics().averageCharWidth() * 24);
    packets->setColumnWidth(EventTableModel::Station, packets->fontMetrics().averageCharWidth() * 22);
    views->addTab(m_who, tr("Transmitters"));
    views->addTab(m_chans, tr("Channels"));
    views->addTab(packets, tr("Packets"));
    connect(packets, &QTableView::activated, this, [this](const QModelIndex& i) { emit eventActivated(m_packets->eventAt(i.row())); });
    connect(m_who, &QTableWidget::cellActivated, this, [this](int r, int) {
        const QTableWidgetItem* it = m_who->item(r, WWho);
        const QVariant lat = it->data(Qt::UserRole + 2), lon = it->data(Qt::UserRole + 3);
        if (lat.isValid() && lon.isValid())
            emit showOnMap(it->data(Qt::UserRole + 4).toString(), m_who->item(r, 0)->data(Qt::UserRole).toString(), lat.toDouble(), lon.toDouble());
    });

    connect(m_main, &QPushButton::clicked, this, [c] {
        if (c->isSelected(kLora))
            c->stop(kLora);
        else
            c->start(kLora);
    });
    connect(c, &MonitorController::changed, this, &LoraPage::refresh);
    connect(e->bus, &dsp::SpectrumBus::rowReady, this, [this](const dsp::SpectrumRow& row) {
        if (row.source == kLora && isVisible())
            m_spec->push(row);
    });
    connect(e, &Engine::eventDecoded, this, &LoraPage::onEvent);
    connect(e->lora.get(), &LoraCollector::channelHeard, this, &LoraPage::onChannel, Qt::QueuedConnection);
    if (qEnvironmentVariableIsSet("SDRINT_LORA_TAB"))   // screenshots
        views->setCurrentIndex(qEnvironmentVariableIntValue("SDRINT_LORA_TAB"));
    connect(ctx, &AppContext::settingsApplied, this, &LoraPage::showWindow);
    connect(e->db, &DatabaseService::eventsResult, this, [this](int id, const QList<Event>& list) {
        if (id == m_eventsRequest)
            loadHistory(list);
    });
    auto* t = new QTimer(this);
    connect(t, &QTimer::timeout, this, &LoraPage::refresh);
    t->start(500);

    EventFilter f;
    f.sources = EventFilter::Mesh | EventFilter::Meshcore | EventFilter::Radio;
    f.windowMs = 24LL * 3600 * 1000;
    f.limit = 3000;
    m_eventsRequest = e->db->requestEvents(f);
    showWindow();
    refresh();
}

void LoraPage::step(int dir)
{
    const double now = m_ctx->settings().loraCenterHz;
    const int band = bandOf(now);
    tune(clampToBand(now + dir * LoraCollector::kStepHz, band));
}

void LoraPage::tune(double hz)
{
    if (!std::isfinite(hz) || hz < 24e6 || hz > 1766e6)
        return;
    hz = std::round(hz / 1e3) * 1e3;
    AppSettings& s = m_ctx->settings();
    if (std::fabs(s.loraCenterHz - hz) < 1) {
        showWindow();
        return;
    }
    s.loraCenterHz = hz;
    m_ctx->settingsChanged();
    m_ctx->engine()->controller->restart(kLora);
    showWindow();
}

void LoraPage::showWindow()
{
    const double c = m_ctx->settings().loraCenterHz;
    m_window->setText(tr("%1 – %2 MHz").arg((c - kHalf) / 1e6, 0, 'f', 3).arg((c + kHalf) / 1e6, 0, 'f', 3));
    const QSignalBlocker b1(m_center), b2(m_band);
    m_center->setValue(c / 1e6);
    const int band = bandOf(c);
    if (band >= 0)
        m_band->setCurrentIndex(band);
    m_down->setEnabled(band < 0 || clampToBand(c - LoraCollector::kStepHz, band) < c - 1);
    m_up->setEnabled(band < 0 || clampToBand(c + LoraCollector::kStepHz, band) > c + 1);
    m_spec->setTargetHz(c);
    m_spec->setBandwidth(LoraCollector::kStepHz);
}

void LoraPage::refresh()
{
    if (!isVisible())
        return;
    Engine* e = m_ctx->engine();
    MonitorController* c = e->controller;
    const SourceStatus st = c->status(kLora);
    const CollectorStats cs = c->collector(kLora)->stats();
    const bool selected = c->isSelected(kLora), active = c->isActive(kLora), paused = e->radio->pausedSources().contains(kLora);
    m_dongle->refresh(m_ctx->settings().loraDeviceId, active ? st.deviceId : QString());
    const ThemeColors& t = theme();
    using device::OwnerState;
    const QColor dot = st.state == OwnerState::Running ? t.ok
                       : st.state == OwnerState::Error ? t.bad
                       : st.state == OwnerState::Stopped ? (c->isWaiting(kLora) ? t.info : t.muted)
                                                         : t.warn;
    const QString text = st.state == OwnerState::Running ? tr("On air")
                         : st.state == OwnerState::Error ? tr("Error")
                         : paused                        ? tr("Paused: the dongle is used for a signal or sweep")
                         : c->isWaiting(kLora)           ? tr("Waiting for its turn")
                         : st.state == OwnerState::Stopped ? tr("Stopped")
                                                           : tr("Starting…");
    m_state->setText(QStringLiteral("<span style='color:%1'>●</span> %2").arg(dot.name(), text));
    m_stats->setText(tr("%1 packets · %2 transmissions found · %3 channels decoding%4")
                         .arg(fmtCount(qint64(cs.validPackets)), fmtCount(qint64(cs.framesDetected)))
                         .arg(e->lora->activeChannels())
                         .arg(cs.lastEventMs ? tr(" · last %1").arg(fmtAgo(cs.lastEventMs, nowUtcMs())) : QString()));
    m_meter->set(active && std::isfinite(cs.levelDbfs) ? (cs.levelDbfs + 60) / 60 : 0, -1, t.source(kLora));
    showStartStop(m_main, selected, tr("Listen to these 2 MHz"), tr("Stop listening"));
    m_main->setEnabled(selected || c->dongleCount() > 0);
    const bool err = st.state == OwnerState::Error && !st.message.isEmpty();
    m_error->setVisible(err);
    if (err) {
        m_error->setText(st.message);
        setStyleSheetIfChanged(m_error, QStringLiteral("color: %1").arg(t.bad.name()));
    }
}

// one more packet from whoever sent it
void LoraPage::addTransmitter(const Event& e)
{
    const int r = rowFor(m_who, e.sourceId);
    const QJsonObject& p = e.payload;
    QTableWidgetItem* who = m_who->item(r, WWho);
    put(m_who, r, WNetwork, p.value(QStringLiteral("network")).toString());
    put(m_who, r, WWho, e.name.isEmpty() ? e.sourceId : e.name);
    who->setToolTip(e.sourceId);
    who->setData(Qt::UserRole + 4, e.source);
    if (e.hasPosition()) {
        who->setData(Qt::UserRole + 2, *e.lat);
        who->setData(Qt::UserRole + 3, *e.lon);
    }
    put(m_who, r, WFreq, QString::number(e.freqMhz, 'f', 4));
    put(m_who, r, WSetting, setting(p.value(QStringLiteral("sf")).toInt(), p.value(QStringLiteral("bandwidth_khz")).toDouble() * 1e3));
    put(m_who, r, WPackets, m_who->item(r, WPackets)->data(Qt::DisplayRole).toInt() + 1);
    put(m_who, r, WRssi, QStringLiteral("%1 dB").arg(p.value(QStringLiteral("rssi_db")).toDouble(), 0, 'f', 1));
    put(m_who, r, WSnr, QStringLiteral("%1 dB").arg(p.value(QStringLiteral("snr_db")).toDouble(), 0, 'f', 1));
    put(m_who, r, WLast, fmtTime(e.tsMs));
    put(m_who, r, WWhat, e.summary);
}

void LoraPage::onEvent(const Event& e)
{
    if (receiverOf(e) != kLora)
        return;
    m_spec->pulse();
    m_packets->prependEvents({e});
    const bool sorting = m_who->isSortingEnabled();
    m_who->setSortingEnabled(false);
    addTransmitter(e);
    m_who->setSortingEnabled(sorting);
}

void LoraPage::loadHistory(const QList<Event>& list)
{
    QList<Event> mine;
    for (const Event& e : list)
        if (receiverOf(e) == kLora)
            mine << e;
    m_packets->setEvents(mine);
    const bool sorting = m_who->isSortingEnabled();
    m_who->setSortingEnabled(false);
    m_who->setRowCount(0);
    for (auto it = mine.crbegin(); it != mine.crend(); ++it)   // oldest first, as they came
        addTransmitter(*it);
    m_who->setSortingEnabled(sorting);
}

void LoraPage::onChannel(const radio::LoraDetection& d)
{
    double snapped = d.freqHz;
    QString plan = d.plan.isEmpty() ? radio::loraPlan(d.freqHz, d.bandwidth, d.sf, &snapped) : d.plan;
    const double f = plan.isEmpty() ? std::round(d.freqHz / 5e3) * 5e3 : snapped;
    const QString key = QStringLiteral("%1/%2/%3").arg(std::llround(f / 25e3)).arg(d.sf).arg(d.bandwidth);
    const bool sorting = m_chans->isSortingEnabled();
    m_chans->setSortingEnabled(false);
    const int r = rowFor(m_chans, key);
    put(m_chans, r, CFreq, QString::number(f / 1e6, 'f', 4));
    put(m_chans, r, CSetting, setting(d.sf, d.bandwidth));
    put(m_chans, r, CLikely, plan.isEmpty() ? tr("LoRa") : plan);
    put(m_chans, r, CHeard, m_chans->item(r, CHeard)->data(Qt::DisplayRole).toInt() + 1);
    put(m_chans, r, CSnr, QStringLiteral("%1 dB").arg(d.snrDb, 0, 'f', 1));
    put(m_chans, r, CLast, fmtTime(nowUtcMs()));
    m_chans->setSortingEnabled(sorting);
}

} // namespace sdrint::ui
