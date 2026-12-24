// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "widgets/contact_dialog.h"

#include "app_context.h"
#include "helpers.h"
#include "map/coords.h"

#include <QApplication>
#include <QClipboard>
#include <QDialogButtonBox>
#include <QFontDatabase>
#include <QJsonDocument>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QVBoxLayout>

namespace sdrint::ui {

namespace {
constexpr int kPackets = 50;   // the latest ones, in full

QString position(double lat, double lon)
{
    return QStringLiteral("%1  (%2, grid %3)").arg(map::formatDecimal(lat, lon), map::formatDms(lat, lon), map::maidenhead(lat, lon));
}
} // namespace

ContactDialog::ContactDialog(AppContext* ctx, QWidget* parent) : QDialog(parent), m_ctx(ctx)
{
    resize(640, 640);
    auto* v = new QVBoxLayout(this);
    m_text = new QPlainTextEdit(this);
    m_text->setReadOnly(true);
    m_text->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    m_text->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    m_text->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    v->addWidget(m_text, 1);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    auto* copy = buttons->addButton(tr("Copy all"), QDialogButtonBox::ActionRole);
    m_map = buttons->addButton(tr("Show on map"), QDialogButtonBox::ActionRole);
    connect(copy, &QPushButton::clicked, this, [this] { QApplication::clipboard()->setText(m_text->toPlainText()); });
    connect(m_map, &QPushButton::clicked, this, [this] {
        if (m_entity.lat && m_entity.lon)
            emit showOnMap(m_entity.source, m_entity.sourceId, *m_entity.lat, *m_entity.lon);
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    v->addWidget(buttons);
    connect(ctx->engine()->db, &DatabaseService::eventsResult, this, [this](int id, const QList<Event>& list) {
        if (id != m_request)
            return;
        m_events = list;
        render();
    });
}

void ContactDialog::showContact(const EntityState& e)
{
    m_entity = e;
    m_events.clear();
    setWindowTitle(tr("%1 – %2").arg(sourceName(e.source), e.name.isEmpty() ? e.sourceId : e.name));
    m_map->setEnabled(e.lat && e.lon);
    EventFilter f;
    f.station = e.sourceId;
    f.stationSource = e.source;
    f.limit = kPackets;
    m_request = m_ctx->engine()->db->requestEvents(f);
    render();
    show();
    raise();
    activateWindow();
}

void ContactDialog::render()
{
    const EntityState& e = m_entity;
    QStringList out;
    auto line = [&out](const QString& key, const QString& value) {
        if (!value.isEmpty())
            out << QStringLiteral("%1 %2").arg(key + QLatin1Char(':'), -14).arg(value);
    };
    line(tr("Name"), e.name.isEmpty() ? e.sourceId : e.name);
    line(tr("ID"), e.sourceId);
    line(tr("Protocol"), sourceName(e.source));
    line(tr("First heard"), e.firstSeenMs ? fmtDateTime(e.firstSeenMs) : QString());
    line(tr("Last heard"), e.lastSeenMs ? tr("%1 (%2)").arg(fmtDateTime(e.lastSeenMs), fmtAgo(e.lastSeenMs, nowUtcMs())) : QString());
    line(tr("Packets"), QString::number(e.eventCount));
    if (e.freqMhz > 0)
        line(tr("Frequency"), QStringLiteral("%1 MHz").arg(e.freqMhz, 0, 'f', 4));
    if (e.lat && e.lon)
        line(tr("Position"), position(*e.lat, *e.lon));
    if (e.altitudeM)
        line(tr("Altitude"), QStringLiteral("%1 m (%2 ft)").arg(*e.altitudeM, 0, 'f', 0).arg(*e.altitudeM / 0.3048, 0, 'f', 0));
    if (e.speedKmh)
        line(tr("Speed"), QStringLiteral("%1 km/h (%2 kt)").arg(*e.speedKmh, 0, 'f', 0).arg(*e.speedKmh / 1.852, 0, 'f', 0));
    if (e.headingDeg)
        line(tr("Heading"), QStringLiteral("%1°").arg(*e.headingDeg, 0, 'f', 0));
    line(tr("Last message"), e.lastSummary);
    if (!e.weather.isEmpty()) {
        QStringList w;
        for (auto it = e.weather.begin(); it != e.weather.end(); ++it)
            w << QStringLiteral("%1=%2").arg(it.key(), it.value().toVariant().toString());
        line(tr("Weather"), tr("%1 (%2)").arg(w.join(QLatin1Char(' ')), fmtDateTime(e.weatherMs)));
    }
    out << QString();
    if (m_request && m_events.isEmpty()) {
        out << tr("Packets: loading…");
    } else {
        out << tr("Latest packets (%1, newest first)").arg(m_events.size());
        for (const Event& x : std::as_const(m_events)) {
            out << QString();
            out << QStringLiteral("── %1%2").arg(fmtDateTime(x.tsMs), x.freqMhz > 0 ? QStringLiteral("  %1 MHz").arg(x.freqMhz, 0, 'f', 4) : QString());
            if (!x.summary.isEmpty())
                out << x.summary;
            if (x.hasPosition())
                out << tr("Position: %1").arg(position(*x.lat, *x.lon));
            if (!x.payload.isEmpty())
                out << QString::fromUtf8(QJsonDocument(x.payload).toJson(QJsonDocument::Indented)).trimmed();
        }
    }
    const int scroll = m_text->verticalScrollBar() ? m_text->verticalScrollBar()->value() : 0;
    m_text->setPlainText(out.join(QLatin1Char('\n')));
    m_text->verticalScrollBar()->setValue(scroll);
}

} // namespace sdrint::ui
