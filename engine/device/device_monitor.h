// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#pragma once

#include "device/device_backend.h"

#include <QObject>
#include <QThread>
#include <QTimer>

namespace sdrint::device {

// Polls the backend for attached dongles every 2 seconds on a worker thread
// (USB enumeration can take a moment) and reports changes.
class DeviceMonitor : public QObject {
    Q_OBJECT
public:
    explicit DeviceMonitor(DeviceBackend* backend, int intervalMs = 2000, QObject* parent = nullptr);
    ~DeviceMonitor() override;

    void start();
    void stop();                         // waits for a scan in progress
    void rescan();                       // asynchronous, result via devicesChanged
    QList<DongleInfo> devices() const { return m_devices; }
    bool hasScanned() const { return m_scanned; }

signals:
    void devicesChanged(const QList<sdrint::device::DongleInfo>& devices);
    void scanned(const QList<sdrint::device::DongleInfo>& devices);   // every scan

private:
    void onResult(const QList<DongleInfo>& list);
    class Worker;
    DeviceBackend* m_backend;
    QThread m_thread;
    Worker* m_worker = nullptr;
    QList<DongleInfo> m_devices;
    bool m_scanned = false;
    int m_interval;
};

} // namespace sdrint::device
