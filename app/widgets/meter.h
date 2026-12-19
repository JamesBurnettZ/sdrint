// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// A thin level bar with an optional squelch mark.
#pragma once

#include "theme.h"

#include <QPainter>
#include <QWidget>
#include <algorithm>

namespace sdrint::ui {

class Meter : public QWidget {
public:
    explicit Meter(QWidget* parent = nullptr) : QWidget(parent)
    {
        setFixedHeight(8);
        setMinimumWidth(80);
    }
    // all 0..1; mark < 0: none
    void set(double level, double mark, const QColor& color)
    {
        if (level == m_level && mark == m_mark && color == m_color)
            return;
        m_level = level;
        m_mark = mark;
        m_color = color;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(theme().panel2);
        p.drawRoundedRect(rect(), 4, 4);
        const double w = std::clamp(m_level, 0.0, 1.0) * width();
        if (w >= 1) {
            p.setBrush(m_color);
            p.drawRoundedRect(QRectF(0, 0, w, height()), 4, 4);
        }
        if (m_mark >= 0)
            p.fillRect(QRectF(std::clamp(m_mark, 0.0, 1.0) * (width() - 2), 0, 2, height()), theme().marker);
    }

private:
    double m_level = 0, m_mark = -1;
    QColor m_color;
};

} // namespace sdrint::ui
