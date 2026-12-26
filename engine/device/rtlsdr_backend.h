// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#pragma once

#include "device/device_backend.h"

#include <QMutex>
#include <QHash>
#include <QSet>
#include <condition_variable>
#include <mutex>
#include <thread>

struct libusb_context;
struct rtlsdr_dev;

namespace sdrint::device {

// Real RTL-SDR dongles through the vendored, statically linked librtlsdr
// (RTL-SDR Blog fork) and libusb-1.0. Each newly plugged-in dongle is opened
// once to check it (tuner, permissions, other programs); other SDR types are
// listed as unsupported.
// Receive only: devices are opened for streaming samples, nothing else.
//
// A dongle whose stream ended cleanly stays open ("parked") for kParkMs, and
// the next open of it takes it as it is: receivers that take turns on one
// dongle retune it instead of closing and opening its USB device every few
// seconds, which after some hours wedges R820T dongles (tuner I2C errors,
// then no samples at all).
class RtlSdrBackend : public DeviceBackend {
public:
    RtlSdrBackend();
    ~RtlSdrBackend() override;

    QString name() const override { return QStringLiteral("RTL-SDR"); }
    QList<DongleInfo> enumerate() override;
    std::unique_ptr<DeviceHandle> open(const QString& id, QString* error) override;

    // called by handles
    void markBusy(const QString& path, bool busy);
    // a clean stream parks the device; otherwise it is closed
    void closeDevice(::rtlsdr_dev* dev, const QString& path, bool park = false);

    static constexpr int kParkMs = 10000;

    // Advice for an error from libusb_open() / rtlsdr_open().
    static QString openProblem(int libusbError);

private:
    struct Probe {
        QString serial;
        QString tuner;
        QString problem;
        qint64 time = 0;
    };
    Probe probe(int index);

    QMutex m_mutex;
    libusb_context* m_ctx = nullptr;
    QSet<QString> m_busyPaths;
    QHash<QString, DongleInfo> m_cache;   // last known info by USB path
    QHash<QString, QString> m_pathById;
    QHash<QString, Probe> m_probes;       // result of opening it, by USB path

    struct Parked {
        ::rtlsdr_dev* dev = nullptr;
        qint64 until = 0;
    };
    QHash<QString, Parked> m_parked;   // by USB path; their paths stay in m_busyPaths
    std::thread m_reaper;              // closes parked devices once their time is up
    std::condition_variable_any m_reaperWake;
    bool m_quit = false;

    QList<DongleInfo> enumerateLocked();
    void closeExpiredLocked(bool all);
};

} // namespace sdrint::device
