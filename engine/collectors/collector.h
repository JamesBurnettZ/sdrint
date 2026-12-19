// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// A collector takes receive samples in and emits normalized events. New
// collectors can be added by subclassing; storage and UI only see Events,
// spectrum rows and Stats.
#pragma once

#include "core/event.h"
#include "device/device_arbiter.h"
#include "dsp/spectrum_tap.h"

#include <QObject>
#include <QPointer>
#include <atomic>

namespace sdrint {

struct CollectorStats {
    quint64 framesDetected = 0;
    quint64 badCrc = 0;
    quint64 validPackets = 0;
    double levelDbfs = -120;
    qint64 lastEventMs = 0;
    double sampleRate = 0;
};

class Collector : public QObject, public device::SampleSink {
    Q_OBJECT
public:
    explicit Collector(QObject* parent = nullptr) : QObject(parent) {}

    virtual QString name() const = 0;          // "APRS", "ADS-B"
    virtual QString source() const = 0;        // "aprs", "adsb"
    virtual device::TuneConfig tuneConfig() const = 0;
    virtual double displayCenterHz() const = 0;
    virtual double sampleRate() const = 0;

    void setSpectrumBus(dsp::SpectrumBus* bus) { m_bus = bus; }
    // display settings for the spectrum tap (thread-safe)
    virtual void setSpectrumOptions(int fftSize, int rowsPerSecond) = 0;

    CollectorStats stats() const;

signals:
    void eventDecoded(const sdrint::Event& e);

protected:
    void publishRow(dsp::SpectrumRow&& row);
    void noteEvent(const Event& e);

    // updated on the device thread, read from the UI thread
    std::atomic<quint64> m_detected{0}, m_badCrc{0}, m_valid{0};
    std::atomic<double> m_level{-120};
    std::atomic<qint64> m_lastEvent{0};
    std::atomic<double> m_rate{0};

private:
    QPointer<dsp::SpectrumBus> m_bus;
};

} // namespace sdrint
