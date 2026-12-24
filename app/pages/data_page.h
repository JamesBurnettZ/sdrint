// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// The Data tab: one row each for APRS, ADS-B, MeshCore, Meshtastic and the 433 MHz
// sensors, with the dongle to use and a Start / Stop button, and a small spectrum while it runs. The receivers are
// the same as in their own tabs; 433 is a signal at 433.92 MHz, whose rtl_433
// decoder names the sensors.
#pragma once

#include "dsp/spectrum_tap.h"
#include "radio/radio_manager.h"

#include <QWidget>

class QLabel;
class QShowEvent;
class QPushButton;

namespace sdrint::ui {

class AppContext;
class DonglePicker;
class SpectrumView;

class DataPage : public QWidget {
    Q_OBJECT
public:
    explicit DataPage(AppContext* ctx, QWidget* parent = nullptr);

    static constexpr double kIsmHz = 433.92e6;
    quint64 ismSignal() const;   // the open signal at 433.92 MHz; 0: none

signals:
    void openService(const QString& source);
    void openSignal(double hz, sdrint::radio::Mode mode);
    void playIsm(const QString& deviceId);   // open the 433.92 MHz signal without showing it
    void stopIsm();                          // close it, and its tab

protected:
    void showEvent(QShowEvent* e) override;

private:
    struct Row {
        QString source;   // empty: 433
        QString title;
        QLabel *name, *state, *stats;
        DonglePicker* dongle;
        QPushButton* play;
        SpectrumView* spec;   // shown while it is started
        QString specSource;   // its rows on the SpectrumBus
        double targetHz = 0;  // its frequency, in the middle of the spectrum
    };
    void refresh();
    void playStop(const Row& r);
    void onRow(const dsp::SpectrumRow& row);

    AppContext* m_ctx;
    QList<Row> m_rows;
    QString m_ismDevice;   // chosen while 433 is stopped
};

} // namespace sdrint::ui
