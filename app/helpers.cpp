// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "helpers.h"

#include "core/event.h"

#include <QDateTime>
#include <QLabel>
#include <QStyle>
#include <QVariant>

#include <algorithm>

namespace sdrint::ui {

QString sourceName(const QString& s)
{
    if (s == kSourceAprs)
        return QStringLiteral("APRS");
    if (s == kSourceAdsb)
        return QStringLiteral("ADS-B");
    if (s == kSourceMesh)
        return QStringLiteral("Meshtastic");
    if (s == kSourceMeshcore)
        return QStringLiteral("MeshCore");
    if (s == kSourceRadio)
        return QStringLiteral("Radio");
    if (s == kSourceIsm)
        return QStringLiteral("433 MHz");
    if (s == kSourceUat)
        return QStringLiteral("UAT");
    if (s == kSourceVdl2)
        return QStringLiteral("VDL2");
    return s;
}

QString fmtCount(qint64 n)
{
    if (n >= 1000000)
        return QString::number(n / 1e6, 'f', 1) + QLatin1Char('M');
    if (n >= 10000)
        return QString::number(n / 1e3, 'f', 1) + QLatin1Char('k');
    return QString::number(n);
}

QString fmtUptime(qint64 s)
{
    if (s >= 86400)
        return QStringLiteral("%1 d %2 h").arg(s / 86400).arg((s % 86400) / 3600);
    if (s >= 3600)
        return QStringLiteral("%1 h %2 min").arg(s / 3600).arg((s % 3600) / 60);
    if (s >= 60)
        return QStringLiteral("%1 min %2 s").arg(s / 60).arg(s % 60);
    return QStringLiteral("%1 s").arg(s);
}

QString fmtAgo(qint64 ts, qint64 now)
{
    const qint64 s = std::max<qint64>(0, (now - ts) / 1000);
    if (s < 60)
        return QStringLiteral("%1 s ago").arg(s);
    if (s < 3600)
        return QStringLiteral("%1 min ago").arg(s / 60);
    if (s < 86400)
        return QStringLiteral("%1 h ago").arg(s / 3600);
    return QStringLiteral("%1 d ago").arg(s / 86400);
}

QString fmtTime(qint64 ts)
{
    return QDateTime::fromMSecsSinceEpoch(ts).toString(QStringLiteral("HH:mm:ss"));
}

QString fmtDateTime(qint64 ts)
{
    return QDateTime::fromMSecsSinceEpoch(ts).toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
}

QString fmtMHz(double hz, int decimals)
{
    return QStringLiteral("%1 MHz").arg(hz / 1e6, 0, 'f', decimals);
}

void setStyleProperty(QWidget* w, const char* name, const QVariant& value)
{
    if (w->property(name) == value)
        return;
    w->setProperty(name, value);
    w->style()->unpolish(w);
    w->style()->polish(w);
    w->update();
}

void setStyleSheetIfChanged(QWidget* w, const QString& styleSheet)
{
    if (w->styleSheet() != styleSheet)
        w->setStyleSheet(styleSheet);
}

QLabel* heading(const QString& text, QWidget* parent)
{
    auto* l = new QLabel(text, parent);
    l->setProperty("heading", true);
    return l;
}

QLabel* mutedLabel(const QString& text, QWidget* parent)
{
    auto* l = new QLabel(text, parent);
    l->setProperty("muted", true);
    return l;
}

} // namespace sdrint::ui
