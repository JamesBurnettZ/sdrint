// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// The whole range of a sweep in one picture, drawn as the sweep goes along,
// with a mark at each hit. Click a signal to open it.
#pragma once

#include "radio/radio_manager.h"

#include <QElapsedTimer>
#include <QPixmap>
#include <QTimer>
#include <QWidget>
#include <vector>

namespace sdrint::ui {

class SweepView : public QWidget {
    Q_OBJECT
public:
    explicit SweepView(radio::HitList* hits, QWidget* parent = nullptr);
    void setRange(double loHz, double hiHz);
    void add(const radio::SweepChunk& c);
    // Where the sweep is verifying signals, and what waits for that.
    void setVerifying(bool sweeping, const QList<double>& now, const QList<double>& queue);

signals:
    void clicked(double hz);

protected:
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mousePressEvent(QMouseEvent* e) override;
    void leaveEvent(QEvent*) override;

private:
    static constexpr int kCols = 2000;
    double hzAt(double x) const;
    double snapToHit(double x) const;
    radio::HitList* m_hits;
    double m_lo = 450e6, m_hi = 470e6, m_at = 0;
    std::vector<float> m_db;   // -999: not looked at yet
    double m_hover = -1;
    QList<double> m_now, m_queue;

    // A signal being verified: a box that slides on to the next one.
    struct Box {
        double hz = 0;      // where it belongs
        double at = 0;      // where it is drawn
        double alpha = 0;   // fades in and out
        bool leaving = false;
    };
    void place(const QList<double>& now);
    void animate();
    void drawBoxes(QPainter& p, int bottom);
    void drawPicture(QPainter& p);   // all that does not move
    void changed();                  // the picture has to be drawn again
    QList<Box> m_boxes;
    QTimer m_frames;
    QElapsedTimer m_clock;
    qint64 m_lastFrame = 0;
    QPixmap m_picture;
    bool m_empty = true;             // nothing swept yet
};

} // namespace sdrint::ui
