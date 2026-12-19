// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#pragma once

#include "device/device_backend.h"

#include <QMutex>
#include <QHash>
#include <QSet>

struct libusb_context;
struct rtlsdr_dev;

namespace sdrint::device {

// Real RTL-SDR dongles through the vendored, statically linked librtlsdr
// (RTL-SDR Blog fork) and libusb-1.0. Each newly plugged-in dongle is opened
// once to check it (tuner, permissions, other programs); other SDR types are
// listed as unsupported.
// Receive only: devices are opened for streaming samples, nothing else.
class RtlSdrBackend : public DeviceBackend {
public:
    RtlSdrBackend();
    ~RtlSdrBackend() override;

    QString name() const override { return QStringLiteral("RTL-SDR"); }
    QList<DongleInfo> enumerate() override;
    std::unique_ptr<DeviceHandle> open(const QString& id, QString* error) override;

    // called by handles
    void markBusy(const QString& path, bool busy);
    void closeDevice(::rtlsdr_dev* dev, const QString& path);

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

    QList<DongleInfo> enumerateLocked();
};

} // namespace sdrint::device
