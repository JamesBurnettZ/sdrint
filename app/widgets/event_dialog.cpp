// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "widgets/event_dialog.h"

#include "map/coords.h"
#include "theme.h"
#include "helpers.h"

#include <QApplication>
#include <QClipboard>
#include <QDialogButtonBox>
#include <QFontDatabase>
#include <QFormLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QVBoxLayout>

namespace sdrint::ui {

EventDialog::EventDialog(const Event& e, QWidget* parent) : QDialog(parent)
{
    setWindowTitle(tr("%1 – %2").arg(sourceName(e.source), e.name.isEmpty() ? e.sourceId : e.name));
    setAttribute(Qt::WA_DeleteOnClose);
    resize(560, 560);
    auto* v = new QVBoxLayout(this);
    auto* form = new QFormLayout;
    auto add = [&](const QString& k, const QString& val) {
        if (val.isEmpty())
            return;
        auto* l = new QLabel(val);
        l->setTextInteractionFlags(Qt::TextSelectableByMouse);
        l->setWordWrap(true);
        form->addRow(k, l);
    };
    add(tr("Time"), fmtDateTime(e.tsMs));
    add(tr("Source"), sourceName(e.source));
    add(tr("ID"), e.sourceId);
    add(tr("Name"), e.name);
    if (e.freqMhz > 0)
        add(tr("Frequency"), QStringLiteral("%1 MHz").arg(e.freqMhz, 0, 'f', 4));
    if (e.hasPosition())
        add(tr("Position"), QStringLiteral("%1   (%2, %3)")
                                .arg(map::formatDecimal(*e.lat, *e.lon), map::formatDms(*e.lat, *e.lon),
                                     map::maidenhead(*e.lat, *e.lon)));
    if (e.altitudeM)
        add(tr("Altitude"), QStringLiteral("%1 m (%2 ft)").arg(*e.altitudeM, 0, 'f', 0).arg(*e.altitudeM / 0.3048, 0, 'f', 0));
    if (e.speedKmh)
        add(tr("Speed"), QStringLiteral("%1 km/h (%2 kt)").arg(*e.speedKmh, 0, 'f', 0).arg(*e.speedKmh / 1.852, 0, 'f', 0));
    if (e.headingDeg)
        add(tr("Heading"), QStringLiteral("%1°").arg(*e.headingDeg, 0, 'f', 0));
    add(tr("Summary"), e.summary);
    v->addLayout(form);
    v->addWidget(mutedLabel(tr("Decoded packet")));
    auto* json = new QPlainTextEdit(QString::fromUtf8(QJsonDocument(e.payload).toJson(QJsonDocument::Indented)));
    json->setReadOnly(true);
    json->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    v->addWidget(json, 1);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    auto* copy = buttons->addButton(tr("Copy JSON"), QDialogButtonBox::ActionRole);
    connect(copy, &QPushButton::clicked, this, [json] { QApplication::clipboard()->setText(json->toPlainText()); });
    if (e.hasPosition()) {
        auto* mapBtn = buttons->addButton(tr("Show on map"), QDialogButtonBox::ActionRole);
        connect(mapBtn, &QPushButton::clicked, this, [this, e] {
            emit showOnMap(e.source, e.sourceId, *e.lat, *e.lon);
            accept();
        });
    }
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    v->addWidget(buttons);
}

} // namespace sdrint::ui
