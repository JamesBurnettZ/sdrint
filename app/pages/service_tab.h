// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// One of the receivers that know their frequency (APRS, ADS-B, Meshtastic,
// MeshCore): start and stop, spectrum, who was heard, and their messages.
#pragma once

#include "core/event.h"
#include "radio/plan.h"

#include <QWidget>

class QLabel;
class QLineEdit;
class QPushButton;
class QTableView;
class QTableWidget;
class QTimer;

namespace sdrint::dsp {
struct SpectrumRow;
}

namespace sdrint::ui {

class AppContext;
class DonglePicker;
class EntityFilterProxy;
class EntityTableModel;
class EventTableModel;
class Meter;
class SpectrumView;

class ServiceTab : public QWidget {
    Q_OBJECT
public:
    ServiceTab(AppContext* ctx, const QString& source, QWidget* parent = nullptr);
    QString source() const { return m_source; }
    QString title() const;
    QColor stateColor() const;
    // The dongle a receiver is set to use (empty: automatic), and choosing one:
    // the same setting as in Settings; a running receiver moves over.
    static QString chosenDevice(AppContext* ctx, const QString& source);
    static void chooseDevice(AppContext* ctx, const QString& source, const QString& id);

signals:
    void openSignal(double hz, sdrint::radio::Mode mode);
    void eventActivated(const sdrint::Event& e);
    void showOnMap(const QString& source, const QString& sourceId, double lat, double lon);

private:
    void refresh();
    void reload();
    QString chosenDevice() const { return chosenDevice(m_ctx, m_source); }
    void chooseDevice(const QString& id) { chooseDevice(m_ctx, m_source, id); }
    bool tunable() const;                      // ADS-B is on one frequency only
    double channelNear(double hz, double hzPerPixel) const;
    void tune(double hz);
    void zoomAt(int steps, double hz, double across);   // hz stays where it is on screen
    void updateSpectrum();                     // the frequency, width and zoom shown
    void onEvent(const Event& e);

    AppContext* m_ctx;
    QString m_source;
    QLabel *m_state, *m_stats, *m_error;
    QPushButton *m_main, *m_solo, *m_back;
    DonglePicker* m_dongle;
    Meter* m_meter;
    SpectrumView* m_spec;
    QLabel* m_zoomText;
    double m_span = 0;           // shown; 0: all that is received
    double m_backHz = 0;         // the frequency before the first click
    EntityTableModel* m_model;
    EntityFilterProxy* m_proxy;
    EventTableModel *m_packets, *m_messages;
    QTimer* m_soon;
    int m_request = 0, m_eventsRequest = 0;
};

} // namespace sdrint::ui
