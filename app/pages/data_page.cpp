// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "pages/data_page.h"

#include "app_context.h"
#include "core/app_paths.h"
#include "helpers.h"
#include "pages/packet_list.h"
#include "pages/service_tab.h"
#include "theme.h"
#include "widgets/dongle_picker.h"
#include "widgets/spectrum_view.h"
#include "widgets/window_combo.h"

#include <QFrame>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSettings>
#include <QSplitter>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

namespace sdrint::ui {

namespace {

// "Open in its own tab": a window with an arrow out of its corner.
QIcon openIcon(const QColor& c)
{
    QPixmap pm(36, 36);
    pm.setDevicePixelRatio(2);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(c, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    QPainterPath box;
    box.moveTo(8, 3.5);
    box.lineTo(3.5, 3.5);
    box.lineTo(3.5, 14.5);
    box.lineTo(14.5, 14.5);
    box.lineTo(14.5, 10);
    p.drawPath(box);
    p.drawLine(QPointF(8.5, 9.5), QPointF(14.5, 3.5));
    p.drawLine(QPointF(10.5, 3.5), QPointF(14.5, 3.5));
    p.drawLine(QPointF(14.5, 3.5), QPointF(14.5, 7.5));
    p.end();
    return QIcon(pm);
}

// Start (a triangle) and Stop (a square), in the colour of the button's text.
QIcon startStopIcon(bool stop, const QColor& c)
{
    QPixmap pm(32, 32);
    pm.setDevicePixelRatio(2);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(c);
    if (stop) {
        p.drawRoundedRect(QRectF(3.5, 3.5, 9, 9), 1.2, 1.2);
    } else {
        QPainterPath tri;
        tri.moveTo(4, 2.5);
        tri.lineTo(13.5, 8);
        tri.lineTo(4, 13.5);
        tri.closeSubpath();
        p.drawPath(tri);
    }
    p.end();
    return QIcon(pm);
}

} // namespace

DataPage::DataPage(AppContext* ctx, QWidget* parent) : QWidget(parent), m_ctx(ctx)
{
    auto* v = new QVBoxLayout(this);
    auto* intro = mutedLabel(tr("Pick a dongle and press Start. Receivers that share a dongle take turns on it; "
                                "a dongle on a signal or the scan is taken from them while it is needed."), this);
    intro->setWordWrap(true);
    v->addWidget(intro);

    auto* card = new QFrame(this);
    card->setProperty("card", true);
    auto* g = new QGridLayout(card);
    g->setColumnStretch(2, 1);
    g->setHorizontalSpacing(14);
    g->setVerticalSpacing(10);

    const struct {
        QString source, name, what;
    } lines[] = {
        {kSourceAprs, tr("APRS"), tr("APRS: stations, positions, weather and messages")},
        {kSourceAdsb, tr("ADS-B"), tr("ADS-B: aircraft on 1090 MHz")},
        {kSourceUat, tr("UAT"), tr("UAT: aircraft on 978 MHz (US, mostly below 18,000 ft), and the traffic the ground stations send")},
        {kSourceVdl2, tr("VDL2"), tr("VDL Mode 2: ACARS messages between airliners and the ground, on up to 8 channels at once")},
        {kSourceMeshcore, tr("MeshCore"), tr("MeshCore: LoRa nodes and repeaters")},
        {kSourceMesh, tr("Meshtastic"), tr("Meshtastic: LoRa nodes")},
        {kSourceIsm, tr("433 MHz"), tr("433 MHz: weather stations, sensors and remotes (rtl_433)")},
    };
    int y = 0;
    for (const auto& l : lines) {
        Row r;
        r.source = l.source;
        r.title = l.name;
        r.what = l.what;
        r.name = new QLabel(card);
        r.name->setToolTip(l.what);
        r.name->setMinimumWidth(90);
        r.state = new QLabel(card);
        r.state->setFixedWidth(r.state->fontMetrics().horizontalAdvance(QStringLiteral("● 00000 error")));
        r.dongle = new DonglePicker(ctx, card);
        r.dongle->setMinimumContentsLength(14);
        r.start = new QPushButton(card);
        r.start->setIconSize(QSize(16, 16));
        r.start->setFixedWidth(44);
        r.spec = new SpectrumView(l.source, card);
        r.spec->setMini(true);
        r.spec->setPeakHold(false);
        r.spec->setAverage(false);
        r.spec->setMinimumWidth(160);
        r.spec->setFixedHeight(54);
        r.spec->setToolTip(tr("What the dongle hears around %1").arg(l.name));
        QSizePolicy keep = r.spec->sizePolicy();
        keep.setRetainSizeWhenHidden(true);   // the rows do not jump when one starts
        r.spec->setSizePolicy(keep);
        r.spec->hide();
        auto* openBtn = new QToolButton(card);
        openBtn->setIcon(openIcon(theme().text));
        connect(ThemeManager::instance(), &ThemeManager::changed, openBtn, [openBtn] { openBtn->setIcon(openIcon(theme().text)); });
        openBtn->setIconSize(QSize(18, 18));
        openBtn->setAutoRaise(true);
        openBtn->setToolTip(tr("Open %1 in its own tab, with the packets and the spectrum").arg(l.name));
        g->addWidget(r.name, y, 0);
        g->addWidget(r.state, y, 1);
        g->addWidget(r.spec, y, 2);
        g->addWidget(r.dongle, y, 3);
        g->addWidget(r.start, y, 4);
        g->addWidget(openBtn, y, 5);
        g->setRowMinimumHeight(y, 72);   // a third taller than the controls need
        ++y;

        const QString src = l.source;
        connect(r.dongle, &DonglePicker::picked, this, [this, src](const QString& id) {
            ServiceTab::chooseDevice(m_ctx, src, id);
            refresh();
        });
        connect(r.start, &QPushButton::clicked, this, [this, i = int(m_rows.size())] { startStop(m_rows[i]); });
        connect(openBtn, &QToolButton::clicked, this, [this, src] { emit openService(src); });
        m_rows.append(r);
    }
    // every decoded packet, below the receivers
    auto* split = new QSplitter(Qt::Vertical, this);
    split->setChildrenCollapsible(false);
    split->addWidget(card);
    auto* bottom = new QWidget(split);
    auto* bv = new QVBoxLayout(bottom);
    bv->setContentsMargins(0, 6, 0, 0);
    bv->setSpacing(6);
    auto* bar = new QHBoxLayout;
    m_search = new QLineEdit(bottom);
    m_search->setPlaceholderText(tr("Search call sign, ICAO, text…"));
    m_search->setClearButtonEnabled(true);
    bar->addWidget(m_search, 1);
    bar->addWidget(mutedLabel(tr("Heard in"), bottom));
    bar->addWidget(new WindowCombo(ctx, bottom));
    bv->addLayout(bar);
    m_packets = new PacketList(ctx, bottom);
    bv->addWidget(m_packets, 1);
    split->addWidget(bottom);
    split->setStretchFactor(0, 0);
    split->setStretchFactor(1, 1);
    split->handle(1)->setToolTip(tr("Drag to share the room between the receivers and the packets"));
    const QString key = QStringLiteral("window/dataSplit");
    split->restoreState(AppPaths::settings()->value(key).toByteArray());
    connect(split, &QSplitter::splitterMoved, this, [split, key] { AppPaths::settings()->setValue(key, split->saveState()); });
    v->addWidget(split, 1);
    connect(m_packets, &PacketList::eventActivated, this, &DataPage::eventActivated);
    connect(m_packets, &PacketList::showOnMap, this, &DataPage::showOnMap);
    auto* delay = new QTimer(this);   // searched in the database
    delay->setSingleShot(true);
    delay->setInterval(300);
    connect(delay, &QTimer::timeout, this, &DataPage::applyFilter);
    connect(m_search, &QLineEdit::textChanged, this, [this, delay] {
        m_packets->setStation({}, {});   // a new search is among all
        delay->start();
    });
    connect(MapModel::of(ctx), &MapModel::windowChanged, this, &DataPage::applyFilter);
    applyFilter();

    Engine* e = ctx->engine();
    connect(e->controller, &MonitorController::changed, this, &DataPage::refresh);
    connect(e->radio, &radio::RadioManager::changed, this, &DataPage::refresh);
    connect(e->bus, &dsp::SpectrumBus::rowReady, this, &DataPage::onRow);
    connect(e, &Engine::eventDecoded, this, [this](const Event& ev) {
        for (Row& r : m_rows)
            if (r.source == ev.source && r.spec->isVisible())
                r.spec->pulse();
    });
    auto* t = new QTimer(this);
    connect(t, &QTimer::timeout, this, &DataPage::refresh);
    t->start(1000);
    refresh();
}

void DataPage::onRow(const dsp::SpectrumRow& row)
{
    if (!isVisible())
        return;
    for (Row& r : m_rows) {
        if (!r.spec->isVisible() || row.source != r.source)
            continue;
        // The dongle is often tuned beside the frequency (away from its DC
        // spike): show the widest part of the row that has it in the middle.
        const double half = r.targetHz > 0 ? std::min(r.targetHz - (row.centerHz - row.sampleRateHz / 2),
                                                      row.centerHz + row.sampleRateHz / 2 - r.targetHz)
                                           : 0;
        if (half > 16 * row.binHz())
            r.spec->setView(r.targetHz, 2 * half);
        else
            r.spec->setView(0, 0);
        r.spec->push(row);
    }
}

void DataPage::applyFilter()
{
    PacketList::Filter f;
    f.text = m_search->text();
    f.windowMin = m_ctx->settings().mapWindowMin;
    m_packets->setFilter(f);
}

void DataPage::showStation(const QString& source, const QString& id, const QString& name)
{
    m_packets->setStation(source, id, name);
}

void DataPage::showEvent(QShowEvent* e)
{
    QWidget::showEvent(e);
    refresh();
}

void DataPage::startStop(const Row& r)
{
    MonitorController* c = m_ctx->engine()->controller;
    const SourceStatus st = c->status(r.source);
    if (c->isSelected(r.source))
        c->stop(r.source);
    else if (st.canResume)
        c->resume(r.source);
    else
        c->start(r.source);
    refresh();
}

void DataPage::refresh()
{
    if (!isVisible())
        return;
    Engine* e = m_ctx->engine();
    MonitorController* c = e->controller;
    const ThemeColors& t = theme();
    const bool dongles = c->dongleCount() > 0;
    using device::OwnerState;
    for (Row& r : m_rows) {
        const SourceStatus st = c->status(r.source);
        const CollectorStats cs = c->collector(r.source)->stats();
        const bool on = c->isSelected(r.source);
        const bool paused = on && e->radio->pausedSources().contains(r.source);
        const QColor col = st.state == OwnerState::Running ? t.ok : st.state == OwnerState::Error ? t.bad
                           : st.state == OwnerState::Stopped ? (c->isWaiting(r.source) ? t.info : t.muted) : t.warn;
        const QString state = st.state == OwnerState::Running ? tr("On air")
                              : st.state == OwnerState::Error ? (st.message.isEmpty() ? tr("Error") : st.message)
                              : paused ? tr("Paused: the dongle is used for a signal or the scan")
                              : c->isWaiting(r.source) ? tr("Waiting for its turn on the dongle")
                              : st.state == OwnerState::Stopped ? (st.canResume ? tr("Stopped: the dongle is back") : tr("Stopped"))
                                                                : tr("Starting…");
        // the dot says how it is; the words are for the mouse, but an error is shown
        QString text = QStringLiteral("<span style='color:%1'>●</span> %2").arg(col.name(), fmtCount(qint64(cs.validPackets)));
        if (st.state == OwnerState::Error)
            text += QStringLiteral(" <span style='color:%1'>%2</span>").arg(t.bad.name(), tr("error").toHtmlEscaped());
        if (r.state->text() != text)
            r.state->setText(text);
        r.state->setToolTip(QStringLiteral("%1\n%2").arg(
            state, cs.lastEventMs ? tr("%n packet(s), the last %1", nullptr, int(cs.validPackets)).arg(fmtAgo(cs.lastEventMs, nowUtcMs()))
                                  : tr("%n packet(s)", nullptr, int(cs.validPackets))));

        r.targetHz = e->targetHz(r.source);
        QString freq = r.targetHz > 0 ? fmtMHz(r.targetHz, 3) : QString();
        if (r.source == kSourceVdl2) {   // several channels: the spectrum shows them all
            const QList<double> ch = m_ctx->settings().radio(r.source).freqsHz;
            if (ch.size() > 1) {
                const auto [lo, hi] = std::minmax_element(ch.begin(), ch.end());
                r.targetHz = (*lo + *hi) / 2;
                freq = QStringLiteral("%1–%2 MHz").arg(*lo / 1e6, 0, 'f', 3).arg(*hi / 1e6, 0, 'f', 3);
            }
        }
        const QString name = QStringLiteral("<b>%1</b><br><span style='color:%2'>%3</span>")
                                 .arg(r.title.toHtmlEscaped(), t.muted.name(), freq);
        if (r.name->text() != name)
            r.name->setText(name);
        if (r.targetHz > 0)
            r.spec->setTargetHz(r.targetHz);
        r.dongle->refresh(ServiceTab::chosenDevice(m_ctx, r.source), c->isActive(r.source) ? st.deviceId : QString());
        r.spec->setVisible(on);
        setStyleProperty(r.start, "role", on ? QStringLiteral("danger") : QStringLiteral("primary"));
        const QString key = on ? QStringLiteral("stop") : QStringLiteral("start");
        if (r.start->property("shows").toString() != key + t.bad.name() + t.accentText.name()) {
            r.start->setProperty("shows", key + t.bad.name() + t.accentText.name());
            r.start->setIcon(startStopIcon(on, on ? t.bad : t.accentText));
        }
        r.start->setToolTip(on ? tr("Stop %1").arg(r.title) : tr("Start %1 on the dongle chosen beside it").arg(r.title));
        r.start->setEnabled(on || dongles);
    }
}

} // namespace sdrint::ui
