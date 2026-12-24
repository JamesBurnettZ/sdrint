// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Small formatting helpers shared by the pages.
#pragma once

#include <QString>
#include <QtGlobal>

class QLabel;
class QPushButton;
class QWidget;

namespace sdrint::ui {

QString sourceName(const QString& sourceId);    // "aprs" -> "APRS"
// A Start / Stop button as an icon (a triangle, a square), with what it does
// in its tooltip; the same on every tab.
void showStartStop(QPushButton* b, bool running, const QString& startTip, const QString& stopTip);
QString fmtCount(qint64 n);                     // 12345 -> "12.3k"
QString fmtUptime(qint64 sec);                  // "3 d 4 h", "2 h 5 min", "42 s"
QString fmtAgo(qint64 tsMs, qint64 nowMs);      // "12 s ago"
QString fmtTime(qint64 tsMs);                   // local "HH:mm:ss"
QString fmtDateTime(qint64 tsMs);               // local "yyyy-MM-dd HH:mm:ss"
QString fmtMHz(double hz, int decimals = 3);    // "144.390 MHz"

// Re-polishes a widget after a dynamic property used by the style sheet changed.
void setStyleProperty(QWidget* w, const char* name, const QVariant& value);
// setStyleSheet() only when the style sheet differs (applying one is slow,
// even when it is the same).
void setStyleSheetIfChanged(QWidget* w, const QString& styleSheet);
QLabel* heading(const QString& text, QWidget* parent = nullptr);
QLabel* mutedLabel(const QString& text = QString(), QWidget* parent = nullptr);

} // namespace sdrint::ui
