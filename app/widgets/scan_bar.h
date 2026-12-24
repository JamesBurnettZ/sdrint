// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// The scanlist at work: a thin bar for every channel scanned, lowest first,
// as high as its level when last looked at, the squelch as a dashed line.
// The channels looked at right now are lit up; over the squelch: green; the
// one the scan stopped at: marked. Hover a bar for its frequency and level.
#pragma once

#include "radio/radio_manager.h"

#include <QWidget>

class QTimer;

namespace sdrint::ui {

class ScanBar : public QWidget {
    Q_OBJECT
public:
    explicit ScanBar(radio::RadioManager* radio, QWidget* parent = nullptr);
    QSize sizeHint() const override { return {400, 64}; }

protected:
    void paintEvent(QPaintEvent*) override;
    void mouseMoveEvent(QMouseEvent* e) override;

private:
    void update_();
    int channelAt(int x) const;
    QRectF plot() const;
    radio::RadioManager* m_radio;
    radio::RadioManager::ScanView m_view;
    radio::RadioManager::ScanStatus m_status;
    QTimer* m_timer;
    int m_phase = 0;   // the "looking" sweep while it stays on one step
};

} // namespace sdrint::ui
