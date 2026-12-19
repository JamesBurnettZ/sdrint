// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#pragma once

#include "device/device_backend.h"

#include <QMutex>
#include <QVector>
#include <atomic>

namespace sdrint::device {

// Produces receive samples for a simulated dongle (see sim/sim_world.h).
class SampleGenerator {
public:
    virtual ~SampleGenerator() = default;
    // Fill pairs I/Q byte pairs for the given tuning at wall-clock time tMs.
    virtual void generate(const TuneConfig& cfg, uint8_t* out, size_t pairs, qint64 tMs) = 0;
};

using GeneratorFactory = std::function<std::unique_ptr<SampleGenerator>(int dongleIndex)>;

// Simulated RTL-SDR dongles for --simulate / --simulate-dongles=N. They go
// through exactly the same arbiter and UI logic as real dongles; samples are
// generated in memory and paced in real time.
class SimBackend : public DeviceBackend {
public:
    SimBackend(int count, GeneratorFactory factory);

    QString name() const override { return QStringLiteral("Simulated"); }
    QList<DongleInfo> enumerate() override;
    std::unique_ptr<DeviceHandle> open(const QString& id, QString* error) override;

    // plug / unplug a simulated dongle (for testing the hot-plug handling)
    void setPresent(int index, bool present);
    int count() const { return m_count; }

    void release(int index);

private:
    int m_count;
    GeneratorFactory m_factory;
    QMutex m_mutex;
    QVector<bool> m_present;
    QVector<bool> m_busy;
    QVector<std::shared_ptr<std::atomic<bool>>> m_unplugged;
};

} // namespace sdrint::device
