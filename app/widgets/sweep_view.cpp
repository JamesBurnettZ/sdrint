// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "widgets/sweep_view.h"

#include "theme.h"

#include <QMouseEvent>
#include <QPainter>
#include <QLinearGradient>
#include <QPolygonF>
#include <QStyle>
#include <algorithm>
#include <cmath>

namespace sdrint::ui {

SweepView::SweepView(radio::HitList* hits, QWidget* parent) : QWidget(parent), m_hits(hits), m_db(kCols, -999.f)
{
    setMouseTracking(true);
    setAttribute(Qt::WA_OpaquePaintEvent);
    setCursor(Qt::CrossCursor);
    connect(hits, &radio::HitList::changed, this, &SweepView::changed);
    connect(ThemeManager::instance(), &ThemeManager::changed, this, &SweepView::changed);
    m_frames.setInterval(40);
    connect(&m_frames, &QTimer::timeout, this, &SweepView::animate);
    m_clock.start();
}

void SweepView::changed()
{
    m_picture = QPixmap();
    update();
}

void SweepView::resizeEvent(QResizeEvent*) { changed(); }

void SweepView::setRange(double lo, double hi)
{
    if (hi < lo)
        std::swap(lo, hi);
    if (lo == m_lo && hi == m_hi)
        return;
    m_lo = lo;
    m_hi = std::max(hi, lo + 100000);
    m_at = 0;
    std::fill(m_db.begin(), m_db.end(), -999.f);
    m_boxes.clear();
    place(m_now);
    changed();
}

void SweepView::add(const radio::SweepChunk& c)
{
    const double first = c.centerHz - double(c.db.size() / 2) * c.binHz;
    const double perCol = (m_hi - m_lo) / kCols;
    const int a = std::max(0, int((c.centerHz - radio::WideReceiver::kStepHz / 2 - m_lo) / perCol));
    const int b = std::min(kCols, int((c.centerHz + radio::WideReceiver::kStepHz / 2 - m_lo) / perCol) + 1);
    for (int i = a; i < b; ++i) {   // the strongest bin of each column, so narrow signals stay visible
        const int k0 = std::max(0, int((m_lo + i * perCol - first) / c.binHz));
        const int k1 = std::min(int(c.db.size()), std::max(k0 + 1, int((m_lo + (i + 1) * perCol - first) / c.binHz)));
        float v = -999;
        for (int k = k0; k < k1; ++k)
            v = std::max(v, c.db[k]);
        if (v > -900)
            m_db[size_t(i)] = v;
    }
    m_at = c.centerHz;
    changed();
}

void SweepView::setVerifying(bool sweeping, const QList<double>& now, const QList<double>& queue)
{
    const double at = sweeping ? m_at : 0;
    if (!m_boxes.isEmpty() && !m_frames.isActive()) {   // it was out of sight
        m_lastFrame = m_clock.elapsed();
        m_frames.start();
    }
    if (at == m_at && now == m_now && queue == m_queue)
        return;
    m_at = at;
    if (now != m_now)
        place(now);
    m_now = now;
    m_queue = queue;
    update();
}

// Boxes whose signal is done move on to the nearest new one.
void SweepView::place(const QList<double>& now)
{
    QList<double> fresh;
    for (const double hz : now)
        if (hz >= m_lo && hz <= m_hi)
            fresh << hz;
    QList<qsizetype> idle;
    for (qsizetype i = 0; i < m_boxes.size(); ++i) {
        if (!m_boxes[i].leaving && fresh.removeOne(m_boxes[i].hz))
            continue;
        idle << i;
    }
    for (const double hz : std::as_const(fresh)) {
        if (idle.isEmpty()) {
            m_boxes.append(Box{hz, hz, 0, false});
            continue;
        }
        const auto best = std::min_element(idle.begin(), idle.end(), [&](qsizetype a, qsizetype b) {
            return std::fabs(m_boxes[a].at - hz) < std::fabs(m_boxes[b].at - hz);
        });
        m_boxes[*best].hz = hz;
        m_boxes[*best].leaving = false;
        idle.erase(best);
    }
    for (const qsizetype i : std::as_const(idle))
        m_boxes[i].leaving = true;
    if (!m_boxes.isEmpty() && !m_frames.isActive()) {
        m_lastFrame = m_clock.elapsed();
        m_frames.start();
    }
}

void SweepView::animate()
{
    if (m_boxes.isEmpty() || !isVisible()) {
        m_frames.stop();
        return;
    }
    const qint64 now = m_clock.elapsed();
    const double dt = double(now - m_lastFrame);
    m_lastFrame = now;
    const bool still = style()->styleHint(QStyle::SH_Widget_Animation_Duration, nullptr, this) <= 0;   // animations are off
    const double slide = still ? 1 : 1 - std::exp(-dt / 160), fade = still ? 1 : 1 - std::exp(-dt / 120);
    const double pixel = (m_hi - m_lo) / std::max(1, width());
    for (Box& b : m_boxes) {
        b.at += (b.hz - b.at) * slide;
        if (std::fabs(b.hz - b.at) < pixel / 2)
            b.at = b.hz;
        b.alpha += ((b.leaving ? 0 : 1) - b.alpha) * fade;
    }
    m_boxes.removeIf([](const Box& b) { return b.leaving && b.alpha < 0.04; });
    update();
}

double SweepView::hzAt(double x) const { return m_lo + std::clamp(x / std::max(1, width()), 0.0, 1.0) * (m_hi - m_lo); }

double SweepView::snapToHit(double x) const
{
    const double hz = hzAt(x), tol = (m_hi - m_lo) / std::max(1, width()) * 7;
    double best = 0;
    for (const radio::Hit& h : m_hits->hits())
        if (h.service.isEmpty() && h.listed() && !h.ignored && std::fabs(h.freqHz - hz) < tol && (best == 0 || std::fabs(h.freqHz - hz) < std::fabs(best - hz)))
            best = h.freqHz;
    return best;
}

void SweepView::mouseMoveEvent(QMouseEvent* e)
{
    m_hover = e->position().x();
    update();
}

void SweepView::leaveEvent(QEvent*)
{
    m_hover = -1;
    update();
}

void SweepView::mousePressEvent(QMouseEvent* e)
{
    if (e->button() != Qt::LeftButton)
        return;
    const double hit = snapToHit(e->position().x());
    emit clicked(hit > 0 ? hit : radio::snapFrequency(hzAt(e->position().x()), 12500));
}

void SweepView::drawPicture(QPainter& p)
{
    const ThemeColors& t = theme();
    p.fillRect(rect(), t.plotBg);
    const int w = width(), bottom = height() - 18;
    std::vector<float> seen;
    for (float v : m_db)
        if (v > -900)
            seen.push_back(v);
    p.setPen(t.gridText);
    QFont small = font();
    small.setPointSizeF(std::max(7.0, small.pointSizeF() * 0.85));
    p.setFont(small);
    for (int i = 0; i <= 8; ++i) {
        const double x = double(w) * i / 8;
        p.setPen(t.grid);
        p.drawLine(QPointF(x, 0), QPointF(x, bottom));
        p.setPen(t.gridText);
        const QRectF r(x - 50, bottom + 2, 100, 16);
        p.drawText(i == 0 ? r.translated(52, 0) : i == 8 ? r.translated(-52, 0) : r,
                   (i == 0 ? Qt::AlignLeft : i == 8 ? Qt::AlignRight : Qt::AlignHCenter) | Qt::AlignTop,
                   QString::number((m_lo + (m_hi - m_lo) * i / 8) / 1e6, 'f', m_hi - m_lo < 5e6 ? 2 : 1));
    }
    m_empty = seen.empty();
    if (m_empty) {
        p.setPen(t.muted);
        p.drawText(QRect(0, 0, w, bottom), Qt::AlignCenter, tr("Start a sweep to see what is on the air here"));
        return;
    }
    std::nth_element(seen.begin(), seen.begin() + long(seen.size() / 5), seen.end());
    const float lo = seen[seen.size() / 5] - 6, hi = std::max(lo + 40, *std::max_element(seen.begin(), seen.end()) + 4);
    auto y = [&](float v) { return bottom - double((v - lo) / (hi - lo)) * bottom; };
    QPolygonF line;
    for (int i = 0; i < kCols; ++i)
        if (m_db[size_t(i)] > -900)
            line << QPointF((i + 0.5) * w / kCols, y(m_db[size_t(i)]));
    QPolygonF area = line;
    area << QPointF(line.last().x(), bottom) << QPointF(line.first().x(), bottom);
    p.setPen(Qt::NoPen);
    p.setBrush(t.traceFill);
    p.drawPolygon(area);
    p.setPen(t.trace);
    p.drawPolyline(line);
    for (const radio::Hit& h : m_hits->hits()) {
        if (!h.service.isEmpty() || !h.listed() || h.ignored || h.freqHz < m_lo || h.freqHz > m_hi)
            continue;
        const double x = (h.freqHz - m_lo) / (m_hi - m_lo) * w;
        p.setPen(Qt::NoPen);
        p.setBrush(h.confidence == radio::Hit::Confirmed ? t.ok : t.muted);
        p.drawPolygon(QPolygonF({QPointF(x - 4, 0), QPointF(x + 4, 0), QPointF(x, 7)}));
    }
}

void SweepView::drawBoxes(QPainter& p, int bottom)
{
    const ThemeColors& t = theme();
    const double w = width();
    const auto xOf = [&](double hz) { return (hz - m_lo) / (m_hi - m_lo) * w; };
    p.save();
    QFont bold = p.font();
    bold.setPointSizeF(bold.pointSizeF() * 1.15);
    bold.setBold(true);
    p.setFont(bold);
    const double lh = p.fontMetrics().height() + 4;
    QList<Box> boxes = m_boxes;
    std::sort(boxes.begin(), boxes.end(), [](const Box& a, const Box& b) { return a.at < b.at; });
    double used = -1e9;   // the labels do not cover each other
    int row = 0;
    const double beat = 0.5 + 0.5 * std::sin(double(m_clock.elapsed()) / 1000 * 2 * M_PI / 1.2);
    for (const Box& b : std::as_const(boxes)) {
        const radio::Hit* h = m_hits->at(b.hz, 1);
        const double x = xOf(b.at), bw = std::clamp(h ? h->widthHz / (m_hi - m_lo) * w : 0, 18.0, 120.0);
        const QRectF box(x - bw / 2, 1, bw, bottom - 2);
        p.setOpacity(b.alpha);
        QColor fill = t.verify;
        fill.setAlpha(40 + int(35 * beat));
        p.setPen(QPen(t.verify, 2.5));
        p.setBrush(fill);
        p.drawRoundedRect(box, 3, 3);
        // a bar of light goes up and down in it
        const double phase = double(m_clock.elapsed() % 1600) / 1600, run = phase < 0.5 ? 2 * phase : 2 - 2 * phase;
        const double bar = std::min(26.0, box.height() / 3), top = box.top() + run * (box.height() - bar);
        QLinearGradient g(0, top, 0, top + bar);
        QColor clear = t.verify, full = t.verify;
        clear.setAlpha(0);
        full.setAlpha(210);
        g.setColorAt(0, clear);
        g.setColorAt(0.5, full);
        g.setColorAt(1, clear);
        p.fillRect(QRectF(box.left() + 2, top, bw - 4, bar), g);
        // its frequency, beside the box
        const QString s = QString::number(b.hz / 1e6, 'f', 4);
        const double tw = p.fontMetrics().horizontalAdvance(s) + 12;
        const double lx = box.right() + 3 + tw > w ? box.left() - 3 - tw : box.right() + 3;
        row = lx < used ? row + 1 : 0;
        used = std::max(used, lx + tw);
        const QRectF label(lx, 9 + row * (lh + 2), tw, lh);
        p.setPen(Qt::NoPen);
        p.setBrush(t.verify);
        p.drawRoundedRect(label, 4, 4);
        p.setPen(t.verifyText);
        p.drawText(label, Qt::AlignCenter, s);
    }
    p.restore();
}

void SweepView::paintEvent(QPaintEvent*)
{
    const ThemeColors& t = theme();
    if (m_picture.isNull() || !qFuzzyCompare(m_picture.devicePixelRatio(), devicePixelRatioF())) {
        m_picture = QPixmap((QSizeF(size()) * devicePixelRatioF()).toSize());
        m_picture.setDevicePixelRatio(devicePixelRatioF());
        QPainter q(&m_picture);
        q.setFont(font());
        drawPicture(q);
    }
    QPainter p(this);
    p.drawPixmap(0, 0, m_picture);
    if (m_empty)
        return;
    const int w = width(), bottom = height() - 18;
    QFont small = font();
    small.setPointSizeF(std::max(7.0, small.pointSizeF() * 0.85));
    p.setFont(small);
    if (m_at > 0) {
        p.setPen(QPen(t.marker, 1.5));
        const double x = (m_at - m_lo) / (m_hi - m_lo) * w;
        p.drawLine(QPointF(x, 0), QPointF(x, bottom));
    }
    p.setPen(QPen(t.verify, 3));   // waiting to be verified
    for (double f : std::as_const(m_queue))
        if (f >= m_lo && f <= m_hi) {
            const double x = (f - m_lo) / (m_hi - m_lo) * w;
            p.drawLine(QPointF(x, bottom - 9), QPointF(x, bottom));
        }
    p.setRenderHint(QPainter::Antialiasing);
    drawBoxes(p, bottom);
    p.setRenderHint(QPainter::Antialiasing, false);
    if (m_hover >= 0) {
        const double snap = snapToHit(m_hover), hz = snap > 0 ? snap : hzAt(m_hover);
        QString s = QStringLiteral("%1 MHz").arg(hz / 1e6, 0, 'f', 4);
        if (const radio::Hit* h = snap > 0 ? m_hits->at(snap, 1) : nullptr; h && !h->protocol.isEmpty())
            s += QStringLiteral(" · ") + h->protocol;
        const double tw = p.fontMetrics().horizontalAdvance(s) + 12;
        const QRectF box(std::clamp(m_hover + 10, 0.0, std::max(0.0, w - tw)), 10, tw, p.fontMetrics().height() + 6);
        p.setPen(t.border);
        p.setBrush(t.panel);
        p.drawRoundedRect(box, 4, 4);
        p.setPen(t.text);
        p.drawText(box, Qt::AlignCenter, s);
    }
}

} // namespace sdrint::ui
