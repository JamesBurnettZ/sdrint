// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// The LoRa tab: 2 MHz of a LoRa band, live spectrum and waterfall, steps of
// 1.8 MHz up and down the band, and what is heard there at any setting: the
// channels, who sent on them, and their packets.
#pragma once

#include "core/event.h"

#include <QWidget>

class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QTableWidget;

namespace sdrint::radio {
struct LoraDetection;
}

namespace sdrint::ui {

class AppContext;
class DonglePicker;
class EventTableModel;
class Meter;
class SpectrumView;

class LoraPage : public QWidget {
    Q_OBJECT
public:
    explicit LoraPage(AppContext* ctx, QWidget* parent = nullptr);

signals:
    void eventActivated(const sdrint::Event& e);
    void showOnMap(const QString& source, const QString& sourceId, double lat, double lon);

private:
    struct Band {
        QString name;
        double lo, hi;
    };
    static const QList<Band>& bands();
    int bandOf(double hz) const;
    double clampToBand(double centerHz, int band) const;
    void tune(double centerHz);
    void step(int dir);
    void refresh();
    void showWindow();
    void onEvent(const Event& e);
    void addTransmitter(const Event& e);
    void onChannel(const radio::LoraDetection& d);
    void loadHistory(const QList<Event>& list);

    AppContext* m_ctx;
    QComboBox* m_band;
    QDoubleSpinBox* m_center;
    QPushButton *m_down, *m_up, *m_main;
    QLabel *m_window, *m_state, *m_stats, *m_error;
    DonglePicker* m_dongle;
    Meter* m_meter;
    SpectrumView* m_spec;
    QTableWidget *m_who, *m_chans;
    EventTableModel* m_packets;
    int m_eventsRequest = 0;
};

} // namespace sdrint::ui
