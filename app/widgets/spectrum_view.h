// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Live spectrum of one receiver: smoothed trace with a filled area, peak
// hold, a slow average "ghost" line, auto range, a frequency grid, the
// monitored frequency, a pulse when a packet is decoded, a hover readout
// and (optionally) a scrolling waterfall underneath.
#pragma once

#include "dsp/spectrum_tap.h"

#include <QElapsedTimer>
#include <QImage>
#include <QList>
#include <QTimer>
#include <QWidget>
#include <deque>
#include <vector>

namespace sdrint::ui {

class SpectrumView : public QWidget {
    Q_OBJECT
public:
    explicit SpectrumView(const QString& source, QWidget* parent = nullptr);

    QString source() const { return m_source; }
    void setLabel(const QString& text);
    void setTargetHz(double hz);
    void setCompact(bool compact);          // dashboard: short, fewer labels
    void setMini(bool mini);                // a small trace in a list: no labels, thin edges
    void setPeakHold(bool on);
    void setAverage(bool on);
    void setAutoRange(bool on, double minDb = -120, double maxDb = -10);
    void setWaterfall(bool on);
    void resetPeaks();
    // Show only this part of the rows that come in; 0: all of it.
    void setView(double centerHz, double spanHz);
    double viewSpan() const { return m_viewSpan; }
    double fullSpan() const { return m_last.sampleRateHz; }   // of the rows; 0: none yet
    void setBandwidth(double hz);           // shaded around the target
    void pulse();                           // a packet was decoded

    void push(const dsp::SpectrumRow& row);
    qint64 lastRowMs() const { return m_lastRowMs; }

signals:
    void clicked(double hz, double hzPerPixel);   // at the line under the mouse
    void ctrlClicked(double hz);                        // the strongest signal there
    // mouse wheel: at this frequency, which is this far across the plot (0..1)
    void zoomed(int steps, double hz, double across);

public:
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent*) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseDoubleClickEvent(QMouseEvent* e) override;
    void wheelEvent(QWheelEvent* e) override;
    void leaveEvent(QEvent*) override;
    void resizeEvent(QResizeEvent*) override;

private:
    QRectF plotRect() const;
    QRectF waterfallRect() const;
    // The waterfall's history is kept as it was received, whatever part of it
    // is shown: zooming, retuning and resizing draw it anew instead of losing it.
    struct Line {
        double firstHz = 0, binHz = 0;
        std::vector<quint8> level;
    };
    static constexpr size_t kMaxLines = 1000;
    void keepLine(const dsp::SpectrumRow& full);
    void paintLine(const Line& l, QRgb* out, int width) const;
    void redrawWaterfall();
    void scrollWaterfall();
    void display(const dsp::SpectrumRow& full, bool isNew);
    static QRgb waterfallColor(double t);   // 0..1
    double hzAt(double x) const;
    void requestFrame();                     // repaint, at most ~30 times a second

    QString m_source;
    QString m_label;
    double m_target = 0;
    double m_viewCenter = 0, m_viewSpan = 0, m_bandwidth = 0;
    int m_wheel = 0;
    bool m_compact = false;
    bool m_mini = false;
    bool m_peakOn = true;
    bool m_avgOn = true;
    bool m_auto = true;
    bool m_waterfallOn = false;
    double m_fixedLo = -120, m_fixedHi = -10;

    std::vector<float> m_cur, m_avg, m_peak;
    std::vector<int> m_peakAge;
    double m_centerHz = 0, m_spanHz = 0;
    double m_lo = -110, m_hi = -30;
    qint64 m_lastRowMs = 0;

    QImage m_waterfall;
    std::deque<Line> m_lines;    // newest first
    dsp::SpectrumRow m_last;     // the latest row, all of it
    QList<qint64> m_pulses;   // start times (ms, m_clock)
    QElapsedTimer m_clock;
    QTimer* m_frame = nullptr;
    qint64 m_lastPaintMs = -1000;
    double m_hoverX = -1;     // 0..1 across the plot, -1 = none
};

} // namespace sdrint::ui
