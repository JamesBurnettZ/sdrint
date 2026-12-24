// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// The Data tab: one row each for APRS, ADS-B, MeshCore, Meshtastic and the
// 433 MHz sensors, with the dongle to use, a Start / Stop button, and a small
// spectrum while it runs. They are the receivers of their own tabs: the ones
// that share a dongle take turns on it, on this computer or through
// remote-sdr alike.
#pragma once

#include "dsp/spectrum_tap.h"

#include <QWidget>

class QLabel;
class QPushButton;
class QShowEvent;

namespace sdrint::ui {

class AppContext;
class DonglePicker;
class SpectrumView;

class DataPage : public QWidget {
    Q_OBJECT
public:
    explicit DataPage(AppContext* ctx, QWidget* parent = nullptr);

signals:
    void openService(const QString& source);

protected:
    void showEvent(QShowEvent* e) override;

private:
    struct Row {
        QString source, title, what;
        QLabel *name, *state;
        DonglePicker* dongle;
        QPushButton* start;
        SpectrumView* spec;   // shown while it is started
        double targetHz = 0;  // its frequency, in the middle of the spectrum
    };
    void refresh();
    void startStop(const Row& r);
    void onRow(const dsp::SpectrumRow& row);

    AppContext* m_ctx;
    QList<Row> m_rows;
};

} // namespace sdrint::ui
