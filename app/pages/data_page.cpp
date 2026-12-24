// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "pages/data_page.h"

#include "app_context.h"
#include "helpers.h"
#include "pages/service_tab.h"
#include "theme.h"
#include "widgets/dongle_picker.h"
#include "widgets/spectrum_view.h"

#include <QFrame>
#include <QGridLayout>
#include <QLabel>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

namespace sdrint::ui {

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
        {kSourceAprs, tr("APRS"), tr("APRS stations, positions and weather")},
        {kSourceAdsb, tr("ADS-B"), tr("Aircraft on 1090 MHz")},
        {kSourceMeshcore, tr("MeshCore"), tr("MeshCore LoRa nodes")},
        {kSourceMesh, tr("Meshtastic"), tr("Meshtastic LoRa nodes")},
        {QString(), tr("433 MHz"), tr("Weather stations, sensors and remotes on 433.92 MHz")},
    };
    int y = 0;
    for (const auto& l : lines) {
        Row r;
        r.source = l.source;
        r.title = l.name;
        r.name = new QLabel(card);
        r.name->setToolTip(l.what);
        auto* text = new QVBoxLayout;
        text->setSpacing(2);
        r.state = new QLabel(card);
        r.stats = mutedLabel(l.what, card);
        r.stats->setWordWrap(true);
        r.stats->setMinimumWidth(200);
        r.stats->setMaximumWidth(260);
        text->addStretch(1);
        text->addWidget(r.state);
        text->addWidget(r.stats);
        text->addStretch(1);
        r.dongle = new DonglePicker(ctx, card);
        r.dongle->setMinimumContentsLength(30);
        r.play = new QPushButton(card);
        r.play->setMinimumWidth(80);
        r.spec = new SpectrumView(l.source.isEmpty() ? kSourceRadio : l.source, card);
        r.spec->setMini(true);
        r.spec->setPeakHold(false);
        r.spec->setAverage(false);
        r.spec->setMinimumWidth(140);
        r.spec->setFixedHeight(54);
        r.spec->setToolTip(tr("What the dongle hears around %1").arg(l.name));
        if (l.source.isEmpty())
            r.spec->setTargetHz(kIsmHz);
        QSizePolicy keep = r.spec->sizePolicy();
        keep.setRetainSizeWhenHidden(true);   // the rows do not jump when one starts
        r.spec->setSizePolicy(keep);
        r.spec->hide();
        auto* open = new QPushButton(tr("Open"), card);
        open->setToolTip(tr("Its own tab, with the packets and the spectrum"));
        g->addWidget(r.name, y, 0);
        g->addLayout(text, y, 1);
        g->addWidget(r.spec, y, 2);
        g->addWidget(r.dongle, y, 3);
        g->addWidget(r.play, y, 4);
        g->addWidget(open, y, 5);
        g->setRowMinimumHeight(y, 72);   // a third taller than the controls need
        ++y;

        const QString src = l.source;
        connect(r.dongle, &DonglePicker::picked, this, [this, src](const QString& id) {
            if (!src.isEmpty()) {
                ServiceTab::chooseDevice(m_ctx, src, id);
            } else {
                m_ismDevice = id;
                if (const quint64 sig = ismSignal())
                    m_ctx->engine()->radio->chooseDevice(sig, id);
            }
            refresh();
        });
        connect(r.play, &QPushButton::clicked, this, [this, i = int(m_rows.size())] { playStop(m_rows[i]); });
        connect(open, &QPushButton::clicked, this, [this, src] {
            if (src.isEmpty())
                emit openSignal(kIsmHz, radio::Mode::Nfm);
            else
                emit openService(src);
        });
        m_rows.append(r);
    }
    v->addWidget(card);
    v->addStretch(1);

    Engine* e = ctx->engine();
    connect(e->controller, &MonitorController::changed, this, &DataPage::refresh);
    connect(e->radio, &radio::RadioManager::changed, this, &DataPage::refresh);
    connect(e->bus, &dsp::SpectrumBus::rowReady, this, &DataPage::onRow);
    connect(e, &Engine::eventDecoded, this, [this](const Event& ev) {
        for (Row& r : m_rows)
            if (!r.source.isEmpty() && r.source == ev.source && r.spec->isVisible())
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
    for (Row& r : m_rows)
        if (r.spec->isVisible() && !r.specSource.isEmpty() && row.source == r.specSource) {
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

quint64 DataPage::ismSignal() const
{
    radio::RadioManager* r = m_ctx->engine()->radio;
    for (const quint64 id : r->openSignals())
        if (std::fabs(r->frequency(id) - kIsmHz) < 1)
            return id;
    return 0;
}

void DataPage::showEvent(QShowEvent* e)
{
    QWidget::showEvent(e);
    refresh();
}

void DataPage::playStop(const Row& r)
{
    if (r.source.isEmpty()) {
        if (ismSignal())
            emit stopIsm();
        else
            emit playIsm(m_ismDevice);
    } else {
        MonitorController* c = m_ctx->engine()->controller;
        const SourceStatus st = c->status(r.source);
        if (c->isSelected(r.source))
            c->stop(r.source);
        else if (st.canResume)
            c->resume(r.source);
        else
            c->start(r.source);
    }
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
    auto dot = [](const QColor& col, const QString& text) { return QStringLiteral("<span style='color:%1'>●</span> %2").arg(col.name(), text.toHtmlEscaped()); };
    for (Row& r : m_rows) {
        bool on = false;
        if (r.source.isEmpty()) {
            const quint64 sig = ismSignal();
            on = sig != 0;
            if (on) {
                const radio::RadioManager::Status st = e->radio->status(sig);
                using S = radio::RadioManager::State;
                const QColor col = st.state == S::Live ? t.ok : st.state == S::Error ? t.bad : st.state == S::NoDongle ? t.muted : t.warn;
                r.state->setText(dot(col, st.state == S::Live ? tr("On air") : st.text));
                r.dongle->refresh(e->radio->chosenDevice(sig), st.device);
                r.specSource = e->radio->spectrumSource(sig);
            } else {
                r.state->setText(dot(t.muted, tr("Stopped")));
                r.dongle->refresh(m_ismDevice, QString());
            }
        } else {
            using device::OwnerState;
            const SourceStatus st = c->status(r.source);
            const CollectorStats cs = c->collector(r.source)->stats();
            on = c->isSelected(r.source);
            const bool paused = e->radio->pausedSources().contains(r.source);
            const QColor col = st.state == OwnerState::Running ? t.ok : st.state == OwnerState::Error ? t.bad
                               : st.state == OwnerState::Stopped ? (c->isWaiting(r.source) ? t.info : t.muted) : t.warn;
            const QString text = st.state == OwnerState::Running ? tr("On air")
                                 : st.state == OwnerState::Error ? (st.message.isEmpty() ? tr("Error") : st.message)
                                 : paused && on ? tr("Paused: the dongle is used for a signal or the scan")
                                 : c->isWaiting(r.source) ? tr("Waiting for its turn")
                                 : st.state == OwnerState::Stopped ? (st.canResume ? tr("Stopped: the dongle is back") : tr("Stopped"))
                                                                   : tr("Starting…");
            r.state->setText(dot(col, text));
            if (cs.validPackets || cs.lastEventMs)
                r.stats->setText(tr("%1 packets%2").arg(fmtCount(qint64(cs.validPackets)),
                                                        cs.lastEventMs ? tr(" · last %1").arg(fmtAgo(cs.lastEventMs, nowUtcMs())) : QString()));
            r.dongle->refresh(ServiceTab::chosenDevice(m_ctx, r.source), c->isActive(r.source) ? st.deviceId : QString());
        }
        if (!r.source.isEmpty())
            r.specSource = r.source;
        const double hz = r.source.isEmpty() ? kIsmHz : e->targetHz(r.source);
        const QString name = QStringLiteral("<b>%1</b><br><span style='color:%2'>%3</span>")
                                 .arg(r.title.toHtmlEscaped(), t.muted.name(), hz > 0 ? fmtMHz(hz, 3) : QString());
        if (r.name->text() != name)
            r.name->setText(name);
        r.targetHz = hz;
        if (hz > 0)
            r.spec->setTargetHz(hz);
        r.spec->setVisible(on);
        r.play->setText(on ? tr("■ Stop") : tr("▶ Start"));
        setStyleProperty(r.play, "role", on ? QStringLiteral("danger") : QStringLiteral("primary"));
        r.play->setEnabled(on || dongles);
    }
}

} // namespace sdrint::ui
