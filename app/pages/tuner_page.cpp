// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "pages/tuner_page.h"

#include "app_context.h"
#include "core/app_paths.h"
#include "helpers.h"
#include "pages/signal_tab.h"
#include "radio/plan.h"
#include "theme.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QTimer>
#include <QVBoxLayout>

namespace sdrint::ui {

TunerPage::TunerPage(AppContext* ctx, QWidget* parent) : QWidget(parent), m_ctx(ctx), m_radio(ctx->engine()->radio)
{
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(14, 12, 14, 8);
    v->setSpacing(8);
    auto* top = new QHBoxLayout;
    top->setSpacing(8);
    m_freq = new QLineEdit(this);
    m_freq->setPlaceholderText(tr("Frequency in MHz, e.g. 460.450"));
    m_freq->setClearButtonEnabled(true);
    m_freq->setMinimumWidth(190);
    m_freq->setMaximumWidth(340);
    QFont big = m_freq->font();
    big.setPointSizeF(big.pointSizeF() * 1.15);
    m_freq->setFont(big);
    m_freq->setText(AppPaths::settings()->value(QStringLiteral("tuner/frequency")).toString());
    m_mode = new QComboBox(this);
    m_mode->addItem(tr("Automatic"), -1);
    for (radio::Mode m : {radio::Mode::Nfm, radio::Mode::Wfm, radio::Mode::Am})
        m_mode->addItem(radio::modeLabel(m), int(m));
    m_mode->setToolTip(tr("How it is heard. What it is gets detected either way."));
    auto* tuneBtn = new QPushButton(tr("Tune"), this);
    tuneBtn->setProperty("role", QStringLiteral("primary"));
    tuneBtn->setToolTip(tr("Listen to it here (Enter)"));
    auto* open = new QPushButton(tr("Open in a tab"), this);
    open->setToolTip(tr("Open it in a tab of its own, next to the others"));
    m_stop = new QPushButton(tr("Stop"), this);
    m_stop->setToolTip(tr("Stop listening here: the dongle is free again"));
    m_message = mutedLabel(QString(), this);
    top->addWidget(m_freq);
    top->addWidget(m_mode);
    top->addWidget(tuneBtn);
    top->addWidget(open);
    top->addWidget(m_stop);
    top->addWidget(m_message, 1);
    v->addLayout(top);
    m_body = new QVBoxLayout;
    m_body->setContentsMargins(0, 0, 0, 0);
    m_empty = mutedLabel(tr("Type in a frequency and press Tune: its spectrum, waterfall and sound appear here, "
                            "and what it is gets detected and decoded."), this);
    m_empty->setAlignment(Qt::AlignCenter);
    m_empty->setWordWrap(true);
    m_body->addWidget(m_empty, 1);
    v->addLayout(m_body, 1);

    connect(tuneBtn, &QPushButton::clicked, this, &TunerPage::tune);
    connect(m_freq, &QLineEdit::returnPressed, this, &TunerPage::tune);
    connect(open, &QPushButton::clicked, this, [this] {
        double hz = 0;
        radio::Mode mode{};
        if (typed(&hz, &mode))
            emit openSignal(hz, mode);
    });
    connect(m_stop, &QPushButton::clicked, this, &TunerPage::stop);
    connect(m_radio, &radio::RadioManager::changed, this, &TunerPage::check);
    m_stop->setEnabled(false);
}

quint64 TunerPage::id() const { return m_view ? m_view->id() : 0; }

bool TunerPage::typed(double* hz, radio::Mode* mode)
{
    *hz = radio::parseFrequency(m_freq->text());
    if (*hz <= 0) {
        m_message->setText(tr("Enter a frequency from 24 to 1766 MHz."));
        setStyleSheetIfChanged(m_message, QStringLiteral("color: %1").arg(theme().bad.name()));
        return false;
    }
    m_message->clear();
    const int m = m_mode->currentData().toInt();
    *mode = m < 0 ? radio::guessMode(*hz) : radio::Mode(m);
    AppPaths::settings()->setValue(QStringLiteral("tuner/frequency"), m_freq->text().trimmed());
    return true;
}

void TunerPage::tune()
{
    double hz = 0;
    radio::Mode mode{};
    if (!typed(&hz, &mode))
        return;
    const quint64 hit = m_radio->hits()->add(hz, mode, true);   // in the list, as a typed-in one
    if (const radio::Hit* h = m_radio->hits()->find(hit))
        hz = h->freqHz;
    if (m_view && m_radio->has(m_view->id())) {
        m_radio->retune(m_view->id(), hz, mode);
        m_radio->focus(m_view->id());
        return;
    }
    const quint64 id = m_radio->open(hz, mode);
    if (!id) {
        m_message->setText(tr("It cannot be received."));
        return;
    }
    delete m_view;
    m_radio->setOrigin(id, QStringLiteral("Tuner"));
    m_view = new SignalTab(m_ctx, id, this);
    connect(m_view, &SignalTab::openSignal, this, &TunerPage::openSignal);
    connect(m_view, &SignalTab::openCodecs, this, &TunerPage::openCodecs);
    m_empty->hide();
    m_body->addWidget(m_view, 1);
    m_stop->setEnabled(true);
    m_radio->focus(id);
}

void TunerPage::stop()
{
    if (!m_view)
        return;
    const quint64 id = m_view->id();
    delete m_view;   // before the signal it shows
    m_view = nullptr;
    if (m_radio->has(id))
        m_radio->close(id);
    m_empty->show();
    m_stop->setEnabled(false);
}

void TunerPage::check()
{
    if (m_view && !m_radio->has(m_view->id()))
        QTimer::singleShot(0, this, [this] {
            if (m_view && !m_radio->has(m_view->id())) {
                delete m_view;
                m_view = nullptr;
                m_empty->show();
                m_stop->setEnabled(false);
            }
        });
}

} // namespace sdrint::ui
