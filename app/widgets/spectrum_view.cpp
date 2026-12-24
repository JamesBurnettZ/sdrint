// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "widgets/spectrum_view.h"

#include "theme.h"
#include "helpers.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QTimer>

#include <QWheelEvent>

#include <array>
#include <cstring>
#include <iterator>

#include <algorithm>
#include <cmath>

namespace sdrint::ui {

namespace {

constexpr int kPulseMs = 900;

double niceStep(double range, double target)
{
    const double raw = range / target;
    const double p = std::pow(10.0, std::floor(std::log10(raw)));
    for (double m : {1.0, 2.0, 2.5, 5.0, 10.0})
        if (raw <= m * p)
            return m * p;
    return 10 * p;
}

} // namespace

SpectrumView::SpectrumView(const QString& source, QWidget* parent) : QWidget(parent), m_source(source)
{
    m_clock.start();
    setMouseTracking(true);
    setAttribute(Qt::WA_OpaquePaintEvent);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    m_frame = new QTimer(this);
    m_frame->setSingleShot(true);
    m_frame->setTimerType(Qt::PreciseTimer);
    connect(m_frame, &QTimer::timeout, this, qOverload<>(&QWidget::update));
    connect(ThemeManager::instance(), &ThemeManager::changed, this, qOverload<>(&QWidget::update));
}

QSize SpectrumView::sizeHint() const
{
    return m_compact ? QSize(480, 120) : QSize(800, m_waterfallOn ? 420 : 240);
}

QSize SpectrumView::minimumSizeHint() const
{
    return m_mini ? QSize(80, 24) : QSize(200, m_compact ? 70 : 140);
}

void SpectrumView::setMini(bool mini)
{
    m_mini = mini;
    m_compact = m_compact || mini;
    updateGeometry();
    requestFrame();
}

void SpectrumView::setLabel(const QString& text)
{
    if (m_label == text)
        return;
    m_label = text;
    requestFrame();
}

void SpectrumView::setTargetHz(double hz)
{
    if (m_target == hz)
        return;
    m_target = hz;
    requestFrame();
}

void SpectrumView::setCompact(bool c)
{
    m_compact = c;
    updateGeometry();
    update();
}

void SpectrumView::setPeakHold(bool on)
{
    m_peakOn = on;
    update();
}

void SpectrumView::setAverage(bool on)
{
    m_avgOn = on;
    update();
}

void SpectrumView::setAutoRange(bool on, double minDb, double maxDb)
{
    m_auto = on;
    m_fixedLo = minDb;
    m_fixedHi = maxDb;
    update();
}

void SpectrumView::setWaterfall(bool on)
{
    if (m_waterfallOn == on)
        return;
    m_waterfallOn = on;
    m_lines.clear();
    m_waterfall = QImage();
    updateGeometry();
    update();
}

void SpectrumView::resetPeaks()
{
    m_peak = m_cur;
    std::fill(m_peakAge.begin(), m_peakAge.end(), 0);
    update();
}

void SpectrumView::pulse()
{
    m_pulses.append(m_clock.elapsed());
    requestFrame();   // painting keeps requesting frames while the pulse fades
}

// New rows, pulses and hovering all ask for a frame; they are painted
// together, at most every 33 ms.
void SpectrumView::requestFrame()
{
    if (m_frame->isActive() || !isVisible())
        return;
    const qint64 since = m_clock.elapsed() - m_lastPaintMs;
    m_frame->start(int(std::clamp<qint64>(33 - since, 0, 33)));
}

void SpectrumView::setView(double centerHz, double spanHz)
{
    if (m_viewCenter == centerHz && m_viewSpan == spanHz)
        return;
    m_viewCenter = centerHz;
    m_viewSpan = spanHz;
    if (!m_last.db.isEmpty())
        display(m_last, false);   // at once, also when nothing is being received
}

void SpectrumView::setBandwidth(double hz)
{
    m_bandwidth = hz;
}

double SpectrumView::hzAt(double x) const
{
    const QRectF p = plotRect();
    return m_centerHz + ((x - p.left()) / p.width() - 0.5) * m_spanHz;
}

void SpectrumView::mousePressEvent(QMouseEvent* e)
{
    const QRectF p = plotRect();
    const double x = e->position().x();
    if (e->button() != Qt::LeftButton || m_cur.empty() || x < p.left() || x > p.right())
        return;
    if (!(e->modifiers() & Qt::ControlModifier)) {
        emit clicked(hzAt(x), m_spanHz / p.width());
        return;
    }
    // the strongest bin within a few pixels
    const double bin = m_spanHz / double(m_cur.size());
    double best = hzAt(x);
    float top = -1e9f;
    for (double hz = hzAt(x - 5); hz <= hzAt(x + 5); hz += bin) {
        const long i = std::lround((hz - m_centerHz) / bin + double(m_cur.size()) / 2);
        if (i >= 0 && size_t(i) < m_cur.size() && m_avg[size_t(i)] > top) {
            top = m_avg[size_t(i)];
            best = hz;
        }
    }
    emit ctrlClicked(best);
}

// The second click of a double-click: the first one has moved the view already.
void SpectrumView::mouseDoubleClickEvent(QMouseEvent* e)
{
    e->accept();
}

void SpectrumView::wheelEvent(QWheelEvent* e)
{
    m_wheel += e->angleDelta().y();
    const int steps = m_wheel / 120;
    m_wheel -= steps * 120;
    if (steps) {
        const QRectF p = plotRect();
        const double across = std::clamp((e->position().x() - p.left()) / p.width(), 0.0, 1.0);
        emit zoomed(steps, m_centerHz + (across - 0.5) * m_spanHz, across);
    }
    e->accept();
}

void SpectrumView::push(const dsp::SpectrumRow& full)
{
    if (full.db.isEmpty())
        return;
    m_last = full;
    if (m_waterfallOn)
        keepLine(full);
    display(full, true);
}

void SpectrumView::display(const dsp::SpectrumRow& full, bool isNew)
{
    dsp::SpectrumRow part;
    if (m_viewSpan > 0 && m_viewSpan < full.sampleRateHz && !full.db.isEmpty()) {
        const double bin = full.binHz();
        const int half = std::max(16, int(m_viewSpan / 2 / bin));
        const int mid = std::clamp(int(std::lround(full.binOf(m_viewCenter))), std::min(half, full.size() / 2),
                                   std::max(full.size() - half, full.size() / 2));
        const int first = std::max(0, mid - half), last = std::min(full.size(), mid + half);
        part.db = full.db.mid(first, last - first);
        part.centerHz = full.binFrequency(first + int(part.db.size()) / 2);
        part.sampleRateHz = double(part.db.size()) * bin;
        part.tsMs = full.tsMs;
    }
    const dsp::SpectrumRow& row = part.db.isEmpty() ? full : part;
    const size_t n = size_t(row.db.size());
    if (n == 0)
        return;
    m_lastRowMs = row.tsMs;
    const bool reset = m_cur.size() != n || row.centerHz != m_centerHz || row.sampleRateHz != m_spanHz;
    m_centerHz = row.centerHz;
    m_spanHz = row.sampleRateHz;
    if (reset) {
        m_cur.assign(row.db.begin(), row.db.end());
        m_avg = m_cur;
        m_peak = m_cur;
        m_peakAge.assign(n, 0);
        m_waterfall = QImage();   // drawn anew from the history
    }
    if (!isNew) {
        requestFrame();
        return;
    }
    for (size_t i = 0; i < n; ++i) {
        const float v = row.db[qsizetype(i)];
        const float a = v > m_cur[i] ? 0.75f : 0.35f;   // fast attack, gentle release
        m_cur[i] += (v - m_cur[i]) * a;
        m_avg[i] += (v - m_avg[i]) * 0.02f;
        if (m_cur[i] >= m_peak[i]) {
            m_peak[i] = m_cur[i];
            m_peakAge[i] = 0;
        } else if (++m_peakAge[i] > 40) {
            m_peak[i] -= 0.25f;
        }
    }
    if (m_auto) {
        std::vector<float> sorted = m_cur;
        const size_t k = n / 5;
        std::nth_element(sorted.begin(), sorted.begin() + qsizetype(k), sorted.end());
        const double floor = sorted[k];
        double top = *std::max_element(m_cur.begin(), m_cur.end());
        if (m_peakOn)
            top = std::max<double>(top, *std::max_element(m_peak.begin(), m_peak.end()));
        const double lo = floor - 12, hi = std::max(top + 6, floor + 35);
        m_lo += (lo - m_lo) * 0.08;
        m_hi += (hi - m_hi) * 0.08;
    } else {
        m_lo = m_fixedLo;
        m_hi = m_fixedHi;
    }
    if (m_waterfallOn)
        scrollWaterfall();
    requestFrame();
}

QRectF SpectrumView::plotRect() const
{
    const double left = m_mini ? 1 : m_compact ? 6 : 44;
    const double top = m_mini ? 1 : m_compact ? 6 : 10;
    const double bottom = m_mini ? 1 : m_compact ? 18 : 24;
    double h = height() - top - bottom;
    if (m_waterfallOn)
        h = std::max(60.0, h * 0.45);
    return QRectF(left, top, std::max(10.0, width() - left - (m_mini ? 1 : 8)), std::max(10.0, h));
}

QRectF SpectrumView::waterfallRect() const
{
    const QRectF p = plotRect();
    const double top = p.bottom() + 24;
    return QRectF(p.left(), top, p.width(), std::max(0.0, height() - top - 4));
}

namespace {
QRgb mixed(double t)
{
    // black -> navy -> teal -> amber -> magenta -> white
    struct Stop {
        double t;
        int r, g, b;
    };
    static const Stop stops[] = {{0.0, 4, 8, 16},     {0.25, 16, 40, 96},  {0.5, 34, 227, 201},
                                 {0.72, 255, 181, 71}, {0.88, 255, 63, 180}, {1.0, 255, 255, 255}};
    for (size_t i = 1; i < std::size(stops); ++i) {
        if (t <= stops[i].t) {
            const Stop& a = stops[i - 1];
            const Stop& b = stops[i];
            const double f = (t - a.t) / (b.t - a.t);
            return qRgb(int(a.r + (b.r - a.r) * f), int(a.g + (b.g - a.g) * f), int(a.b + (b.b - a.b) * f));
        }
    }
    return qRgb(255, 255, 255);
}
} // namespace

QRgb SpectrumView::waterfallColor(double t)
{
    // worked out once for 256 levels: this is called for every pixel of every line
    static const std::array<QRgb, 256> table = [] {
        std::array<QRgb, 256> a{};
        for (size_t k = 0; k < a.size(); ++k)
            a[k] = mixed(double(k) / 255);
        return a;
    }();
    return table[size_t(std::clamp(t, 0.0, 1.0) * 255)];
}

namespace {
// levels as bytes: -160 to +10 dB in steps of 2/3 dB
quint8 toByte(float db) { return quint8(std::clamp((db + 160.f) * 1.5f, 0.f, 255.f)); }
} // namespace

void SpectrumView::keepLine(const dsp::SpectrumRow& full)
{
    Line l;
    if (m_lines.size() >= kMaxLines) {   // reuse the oldest one's memory
        l = std::move(m_lines.back());
        m_lines.pop_back();
    }
    l.binHz = full.binHz();
    l.firstHz = full.binFrequency(0);
    l.level.resize(size_t(full.db.size()));
    std::transform(full.db.begin(), full.db.end(), l.level.begin(), toByte);
    m_lines.push_front(std::move(l));
}

void SpectrumView::paintLine(const Line& l, QRgb* out, int w) const
{
    // the colour of each possible level, at the current range
    QRgb colors[256];
    const double range = std::max(1.0, m_hi - m_lo);
    for (int i = 0; i < 256; ++i)
        colors[i] = waterfallColor((i / 1.5 - 160 - m_lo) / range);
    const double left = (m_centerHz - m_spanHz / 2 - l.firstHz) / l.binHz, perPixel = m_spanHz / l.binHz / w;
    const long n = long(l.level.size());
    for (int x = 0; x < w; ++x) {
        // max of the bins under this pixel, so narrow signals stay visible
        const long b0 = long(std::floor(left + x * perPixel));
        const long b1 = std::max(b0 + 1, long(std::floor(left + (x + 1) * perPixel)));
        quint8 v = 0;
        for (long b = std::max(0L, b0); b < std::min(b1, n); ++b)
            v = std::max(v, l.level[size_t(b)]);
        out[x] = colors[v];
    }
}

// All of it, from the history.
void SpectrumView::redrawWaterfall()
{
    const QRectF wr = waterfallRect();
    const int w = std::max(1, int(wr.width())), h = std::max(1, int(wr.height()));
    m_waterfall = QImage(w, h, QImage::Format_RGB32);
    m_waterfall.fill(waterfallColor(0));
    if (m_spanHz <= 0)
        return;
    const int rows = std::min(h, int(m_lines.size()));
    for (int y = 0; y < rows; ++y)
        paintLine(m_lines[size_t(y)], reinterpret_cast<QRgb*>(m_waterfall.scanLine(y)), w);
}

// The newest line on top, the rest one down.
void SpectrumView::scrollWaterfall()
{
    const QRectF wr = waterfallRect();
    const int w = std::max(1, int(wr.width())), h = std::max(1, int(wr.height()));
    if (m_waterfall.size() != QSize(w, h)) {
        redrawWaterfall();
        return;
    }
    const qsizetype bpl = m_waterfall.bytesPerLine();
    uchar* bits = m_waterfall.bits();
    std::memmove(bits + bpl, bits, size_t(bpl) * size_t(h - 1));
    paintLine(m_lines.front(), reinterpret_cast<QRgb*>(m_waterfall.scanLine(0)), w);
}

void SpectrumView::resizeEvent(QResizeEvent*)
{
    m_waterfall = QImage();   // drawn anew from the history
}

void SpectrumView::mouseMoveEvent(QMouseEvent* e)
{
    const QRectF p = plotRect();
    const double x = e->position().x();
    m_hoverX = (x >= p.left() && x <= p.right()) ? (x - p.left()) / p.width() : -1;
    requestFrame();
}

void SpectrumView::leaveEvent(QEvent*)
{
    m_hoverX = -1;
    update();
}

void SpectrumView::paintEvent(QPaintEvent*)
{
    m_lastPaintMs = m_clock.elapsed();
    const ThemeColors& c = theme();
    const QColor color = c.source(m_source);
    QPainter p(this);
    p.fillRect(rect(), c.plotBg);
    const QRectF pr = plotRect();
    QFont small = font();
    small.setPointSizeF(std::max(7.0, small.pointSizeF() * 0.85));
    p.setFont(small);
    const QFontMetricsF fm(small);

    const double lo = m_lo, hi = std::max(m_lo + 1, m_hi);
    auto yOf = [&](double db) { return pr.bottom() - (db - lo) / (hi - lo) * pr.height(); };
    const bool haveData = !m_cur.empty() && m_spanHz > 0;
    auto xOfHz = [&](double hz) { return pr.left() + ((hz - m_centerHz) / m_spanHz + 0.5) * pr.width(); };

    // grid: dB (the lines are drawn over the filled area, below)
    QVector<QLineF> gridLines;
    const double dbStep = niceStep(hi - lo, m_compact ? 3 : 6);
    for (double v = std::ceil(lo / dbStep) * dbStep; v <= hi; v += dbStep) {
        const double y = std::round(yOf(v)) + 0.5;
        gridLines.append(QLineF(pr.left(), y, pr.right(), y));
        if (!m_compact) {
            p.setPen(c.gridText);
            p.drawText(QRectF(0, y - 8, pr.left() - 6, 16), Qt::AlignRight | Qt::AlignVCenter, QString::number(v, 'f', 0));
        }
    }
    // grid: frequency
    if (haveData) {
        const double fStep = niceStep(m_spanHz, m_compact ? 4 : 8);
        const double f0 = m_centerHz - m_spanHz / 2;
        const int decimals = fStep >= 1e6 ? 1 : fStep >= 1e5 ? 2 : fStep >= 1e4 ? 3 : 4;
        for (double f = std::ceil(f0 / fStep) * fStep; f <= f0 + m_spanHz; f += fStep) {
            const double x = std::round(xOfHz(f)) + 0.5;
            gridLines.append(QLineF(x, pr.top(), x, pr.bottom()));
            const QString label = QString::number(f / 1e6, 'f', decimals);
            const double half = fm.horizontalAdvance(label) / 2 + 2;
            if (m_mini || x - half < pr.left() || x + half > pr.right())
                continue;   // no room, or would be cut off at the edge
            p.setPen(c.gridText);
            p.drawText(QRectF(x - 40, pr.bottom() + 2, 80, fm.height()), Qt::AlignHCenter | Qt::AlignTop, label);
        }
    }
    if (!haveData) {
        p.setPen(QPen(c.grid, 1));
        p.drawLines(gridLines);
    }
    p.setPen(QPen(c.border, 1));
    p.setBrush(Qt::NoBrush);
    p.drawRect(pr);

    if (haveData) {
        p.save();
        p.setClipRect(pr);
        const size_t n = m_cur.size();
        auto xOfBin = [&](size_t i) { return pr.left() + (double(i) + 0.5) / n * pr.width(); };
        auto lineOf = [&](const std::vector<float>& v) {
            QPainterPath path;
            // one point per pixel column (max of its bins), so big FFTs stay fast
            const int cols = std::max(1, int(pr.width()));
            const size_t step = std::max<size_t>(1, n / size_t(cols));
            for (size_t i = 0; i < n; i += step) {
                float m = v[i];
                for (size_t j = i + 1; j < std::min(n, i + step); ++j)
                    m = std::max(m, v[j]);
                const QPointF pt(xOfBin(i + step / 2), yOf(m));
                if (i == 0)
                    path.moveTo(pt);
                else
                    path.lineTo(pt);
            }
            return path;
        };
        p.setRenderHint(QPainter::Antialiasing, false);
        const QPainterPath trace = lineOf(m_cur);
        QPainterPath fill = trace;
        fill.lineTo(pr.right(), pr.bottom());
        fill.lineTo(pr.left(), pr.bottom());
        fill.closeSubpath();
        // opaque colours (the trace colour mixed into the background): no blending, much faster
        QLinearGradient g(pr.topLeft(), pr.bottomLeft());
        const double a = (c.dark ? 90 : 70) / 255.0;
        const QColor top = QColor::fromRgbF(float(c.plotBg.redF() + (color.redF() - c.plotBg.redF()) * a),
                                            float(c.plotBg.greenF() + (color.greenF() - c.plotBg.greenF()) * a),
                                            float(c.plotBg.blueF() + (color.blueF() - c.plotBg.blueF()) * a));
        g.setColorAt(0, top);
        g.setColorAt(1, c.plotBg);
        // the fill's edge is under the trace: no antialiasing needed (much faster)
        p.setPen(Qt::NoPen);
        p.setBrush(g);
        p.drawPath(fill);
        p.setPen(QPen(c.grid, 1));
        p.drawLines(gridLines);
        // target marker
        if (m_target > 0) {
            const double x = xOfHz(m_target);
            if (m_bandwidth > 0) {
                QColor band = c.marker;
                band.setAlpha(30);
                p.fillRect(QRectF(QPointF(xOfHz(m_target - m_bandwidth / 2), pr.top()),
                                  QPointF(xOfHz(m_target + m_bandwidth / 2), pr.bottom())), band);
            }
            QColor mk = c.marker;
            mk.setAlpha(140);
            p.setPen(QPen(mk, 1, Qt::DashLine));
            p.drawLine(QPointF(x, pr.top()), QPointF(x, pr.bottom()));
            // pulses
            const qint64 now = m_clock.elapsed();
            for (int i = int(m_pulses.size()) - 1; i >= 0; --i) {
                const qint64 age = now - m_pulses[i];
                if (age > kPulseMs) {
                    m_pulses.removeAt(i);
                    continue;
                }
                const double f = double(age) / kPulseMs;
                QColor pc = color;
                pc.setAlphaF(0.55 * (1 - f));
                p.setPen(Qt::NoPen);
                p.setBrush(pc);
                const double w = 4 + f * 40;
                p.drawRect(QRectF(x - w / 2, pr.top(), w, pr.height()));
            }
            if (!m_pulses.isEmpty())
                requestFrame();   // the pulse is still fading
        }
        if (m_avgOn) {
            p.setRenderHint(QPainter::Antialiasing);
            QPen ap(c.average, 1);
            ap.setCosmetic(true);
            p.setPen(ap);
            p.setBrush(Qt::NoBrush);
            p.drawPath(lineOf(m_avg));
        }
        p.setRenderHint(QPainter::Antialiasing);
        p.setBrush(Qt::NoBrush);
        // A ~1.5 px trace as a few 1 px cosmetic lines side by side: Qt draws
        // 1 px antialiased lines on a fast path, wider ones 20x slower.
        {
            QPen tp(color, 1);
            tp.setCosmetic(true);
            p.setPen(tp);
            const qreal dpr = devicePixelRatioF();
            const int passes = std::max(2, int(std::lround(1.5 * dpr)));
            for (int i = 0; i < passes; ++i) {
                const double o = (i - (passes - 1) / 2.0) * 0.6 / dpr;
                p.translate(o, o);
                p.drawPath(trace);
                p.translate(-o, -o);
            }
        }
        if (m_peakOn) {
            QColor pk = c.peak;
            QPen pp(pk, 1);
            pp.setCosmetic(true);
            p.setPen(pp);
            p.drawPath(lineOf(m_peak));
        }
        p.restore();
        p.setRenderHint(QPainter::Antialiasing);

        // hover readout (no room for it in a mini one)
        if (m_hoverX >= 0 && !m_mini) {
            const double x = pr.left() + m_hoverX * pr.width();
            const size_t bin = std::min(n - 1, size_t(m_hoverX * n));
            const double hz = m_centerHz + (m_hoverX - 0.5) * m_spanHz;
            p.setPen(QPen(c.muted, 1, Qt::DotLine));
            p.drawLine(QPointF(x, pr.top()), QPointF(x, pr.bottom()));
            const QString t = QStringLiteral("%1 MHz  %2 dB").arg(hz / 1e6, 0, 'f', 4).arg(m_cur[bin], 0, 'f', 1);
            const double tw = fm.horizontalAdvance(t) + 12;
            QRectF box(std::min(x + 8, pr.right() - tw), pr.top() + 4, tw, fm.height() + 6);
            p.setPen(c.border);
            p.setBrush(c.panel);
            p.drawRoundedRect(box, 4, 4);
            p.setPen(c.text);
            p.drawText(box, Qt::AlignCenter, t);
        }
    } else {
        p.setPen(c.muted);
        p.drawText(pr, Qt::AlignCenter, m_mini ? tr("Waiting…") : tr("Waiting for samples…"));
    }

    // label
    if (!m_label.isEmpty()) {
        QFont bold = font();
        bold.setBold(true);
        p.setFont(bold);
        const QFontMetricsF bfm(bold);
        const QRectF lr(pr.left() + 8, pr.top() + 4, bfm.horizontalAdvance(m_label) + 12, bfm.height() + 4);
        QColor bg = c.plotBg;
        bg.setAlpha(190);
        p.setPen(Qt::NoPen);
        p.setBrush(bg);
        p.drawRoundedRect(lr, 4, 4);
        p.setPen(color);
        p.drawText(lr, Qt::AlignCenter, m_label);
    }

    if (m_waterfallOn) {
        const QRectF wr = waterfallRect();
        if (m_waterfall.isNull() || m_waterfall.size() != QSize(std::max(1, int(wr.width())), std::max(1, int(wr.height()))))
            redrawWaterfall();
        if (m_waterfall.isNull()) {
            p.fillRect(wr, QColor::fromRgb(waterfallColor(0)));
        } else {
            p.drawImage(wr.topLeft(), m_waterfall);
        }
        if (m_hoverX >= 0 && haveData) {
            const double x = wr.left() + m_hoverX * wr.width();
            p.setPen(QPen(QColor(255, 255, 255, 170), 1, Qt::DotLine));
            p.drawLine(QPointF(x, wr.top()), QPointF(x, wr.bottom()));
        }
        p.setPen(QPen(c.border, 1));
        p.setBrush(Qt::NoBrush);
        p.drawRect(wr);
    }
}

} // namespace sdrint::ui
