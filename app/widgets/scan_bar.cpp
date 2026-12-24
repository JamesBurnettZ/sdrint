// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "widgets/scan_bar.h"

#include "theme.h"

#include <QMouseEvent>
#include <QPainter>
#include <QTimer>
#include <QToolTip>
#include <algorithm>
#include <cmath>

namespace sdrint::ui {

namespace {
constexpr double kTopDb = 40;   // the top of the bar
}

ScanBar::ScanBar(radio::RadioManager* radio, QWidget* parent) : QWidget(parent), m_radio(radio), m_timer(new QTimer(this))
{
    setMinimumHeight(52);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setMouseTracking(true);
    m_timer->setInterval(100);
    connect(m_timer, &QTimer::timeout, this, &ScanBar::update_);
    connect(m_radio, &radio::RadioManager::changed, this, &ScanBar::update_);
    connect(m_radio, &radio::RadioManager::scanlistChanged, this, &ScanBar::update_);
    update_();
}

void ScanBar::update_()
{
    m_status = m_radio->scanStatus();
    m_view = m_radio->scanView();
    if (m_status.on && !m_timer->isActive())
        m_timer->start();
    else if (!m_status.on)
        m_timer->stop();
    ++m_phase;
    update();
}

QRectF ScanBar::plot() const { return QRectF(rect()).adjusted(1, 1, -1, -14); }

int ScanBar::channelAt(int x) const
{
    const int n = int(m_view.channels.size());
    const QRectF p = plot();
    if (n == 0 || x < p.left() || x > p.right())
        return -1;
    return std::clamp(int((x - p.left()) / p.width() * n), 0, n - 1);
}

void ScanBar::paintEvent(QPaintEvent*)
{
    QPainter g(this);
    const ThemeColors& t = theme();
    const QRectF p = plot();
    g.fillRect(p, t.plotBg);
    g.setPen(t.border);
    g.drawRect(p.adjusted(-0.5, -0.5, 0.5, 0.5));
    const int n = int(m_view.channels.size());
    QFont f = font();
    f.setPointSizeF(f.pointSizeF() * 0.85);
    g.setFont(f);
    if (n == 0) {
        g.setPen(t.muted);
        g.drawText(p, Qt::AlignCenter, tr("Nothing ticked to scan"));
        return;
    }
    auto yOf = [&](double db) { return p.bottom() - std::clamp(db, 0.0, kTopDb) / kTopDb * p.height(); };
    const double w = p.width() / n;
    const bool on = m_status.on && m_status.running;
    // the channels looked at now: a light band, sweeping over them while the scan stays on one step
    if (on && !m_view.stepNow.isEmpty()) {
        QColor band = t.accent;
        band.setAlpha(45);
        for (const int i : std::as_const(m_view.stepNow))
            g.fillRect(QRectF(p.left() + i * w, p.top(), std::max(w, 1.0), p.height()), band);
        const int lo = m_view.stepNow.first(), hi = m_view.stepNow.last();
        const double span = (hi - lo + 1) * w, x0 = p.left() + lo * w;
        const double x = x0 + std::fmod(m_phase * span / 12.0, std::max(span, 1.0));
        QLinearGradient sweep(x - 24, 0, x, 0);
        QColor c = t.accent;
        c.setAlpha(0);
        sweep.setColorAt(0, c);
        c.setAlpha(130);
        sweep.setColorAt(1, c);
        g.fillRect(QRectF(std::max(x0, x - 24), p.top(), std::min(24.0, x - x0), p.height()), sweep);
    }
    // the bars
    int stoppedAt = -1;
    for (int i = 0; i < n; ++i) {
        const radio::ScanChannel& c = m_view.channels[i];
        if (m_status.freqHz > 0 && std::fabs(c.freqHz - m_status.freqHz) < 1 && c.mode == m_status.mode)
            stoppedAt = i;
        double db = i < m_view.levelDb.size() ? m_view.levelDb[i] : -99;
        if (i == stoppedAt)   // what it hears now, not what it saw when it stopped
            db = m_status.open ? m_status.snrDb : -99;
        if (db <= -99)
            continue;
        const bool over = db >= m_view.squelchDb;
        QColor col = over ? t.ok : t.trace;
        if (!on)
            col.setAlpha(110);
        const double x = p.left() + i * w, bw = std::max(1.0, w - (w > 4 ? 1 : 0));
        g.fillRect(QRectF(x, yOf(db), bw, p.bottom() - yOf(db)), col);
    }
    // the squelch
    QPen dash(t.warn, 1, Qt::DashLine);
    g.setPen(dash);
    const double ys = yOf(m_view.squelchDb);
    g.drawLine(QPointF(p.left(), ys), QPointF(p.right(), ys));
    // stopped here
    if (stoppedAt >= 0) {
        const double x = p.left() + (stoppedAt + 0.5) * w;
        g.setPen(QPen(m_status.open ? t.ok : t.text, 2));
        g.drawLine(QPointF(x, p.top()), QPointF(x, p.bottom()));
        QPolygonF tri{{x - 5, p.top()}, {x + 5, p.top()}, {x, p.top() + 6}};
        g.setBrush(m_status.open ? t.ok : t.text);
        g.setPen(Qt::NoPen);
        g.drawPolygon(tri);
    }
    // the ends
    g.setPen(t.muted);
    const QRectF below(p.left(), p.bottom() + 1, p.width(), 13);
    auto mhz = [](double hz) { return QString::number(hz / 1e6, 'f', 4); };
    g.drawText(below, Qt::AlignLeft | Qt::AlignVCenter, mhz(m_view.channels.first().freqHz));
    g.drawText(below, Qt::AlignRight | Qt::AlignVCenter, tr("%1 MHz").arg(mhz(m_view.channels.last().freqHz)));
    g.drawText(below, Qt::AlignHCenter | Qt::AlignVCenter, tr("%n channel(s)", nullptr, n));
}

void ScanBar::mouseMoveEvent(QMouseEvent* e)
{
    const int i = channelAt(int(e->position().x()));
    if (i < 0) {
        QToolTip::hideText();
        return;
    }
    const double db = i < m_view.levelDb.size() ? m_view.levelDb[i] : -99;
    const QString level = db > -99 ? tr("%1 dB over the noise").arg(db, 0, 'f', 0) : tr("not looked at yet");
    QToolTip::showText(e->globalPosition().toPoint(),
                       tr("%1 MHz · %2 · %3").arg(QString::number(m_view.channels[i].freqHz / 1e6, 'f', 4), radio::modeLabel(m_view.channels[i].mode), level),
                       this);
}

} // namespace sdrint::ui
