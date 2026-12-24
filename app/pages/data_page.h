// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// The Data tab: one row each for APRS, ADS-B, MeshCore, Meshtastic and the
// 433 MHz sensors, with the dongle to use, a Start / Stop button, and a small
// spectrum while it runs. They are the receivers of their own tabs: the ones
// that share a dongle take turns on it, on this computer or through
// remote-sdr alike. Below them, every decoded packet.
#pragma once

#include "core/event.h"
#include "dsp/spectrum_tap.h"

#include <QWidget>

class QLabel;
class QLineEdit;
class QPushButton;
class QShowEvent;

namespace sdrint::ui {

class AppContext;
class DonglePicker;
class PacketList;
class SpectrumView;

class DataPage : public QWidget {
    Q_OBJECT
public:
    explicit DataPage(AppContext* ctx, QWidget* parent = nullptr);

    // Only the packets of this one (an empty id: everybody's).
    void showStation(const QString& source, const QString& id, const QString& name);

signals:
    void openService(const QString& source);
    void eventActivated(const sdrint::Event& e);
    void showOnMap(const QString& source, const QString& sourceId, double lat, double lon);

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
    void applyFilter();

    AppContext* m_ctx;
    QList<Row> m_rows;
    PacketList* m_packets;
    QLineEdit* m_search;
};

} // namespace sdrint::ui
