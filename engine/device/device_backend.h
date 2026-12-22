// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Abstract receive-only device interface. Implementations: the real
// RTL-SDR backend (vendored librtlsdr/libusb), simulated dongles for
// --simulate, and a fake backend in the tests.
#pragma once

#include <QList>
#include <QMetaType>
#include <QString>
#include <cstdint>
#include <functional>
#include <memory>

namespace sdrint::device {

struct DongleInfo {
    QString id;              // stable key (serial or USB port path)
    int index = -1;          // backend index at enumeration time
    QString name;            // human readable model name
    QString manufacturer;
    QString product;
    QString serial;
    uint16_t vid = 0;
    uint16_t pid = 0;
    QString usbPath;         // bus-port path, e.g. "3-2.1"
    QString usbSpeed;        // "USB 2.0 High-Speed", ...
    QString host;            // the computer it is plugged into, for a network dongle
    QString tuner;           // tuner chip found when the dongle was probed
    bool supported = true;   // false: a kind of SDR sdrint cannot use
    bool openable = true;    // false: found, but cannot be used (see problem)
    bool inUse = false;      // opened by sdrint right now
    QString problem;         // why it cannot be used (openable == false)
    QString warning;         // usable, but something is not right
    bool simulated = false;

    QString displayName() const;
    bool operator==(const DongleInfo& o) const
    {
        return id == o.id && openable == o.openable && name == o.name && serial == o.serial
               && problem == o.problem && warning == o.warning && tuner == o.tuner && supported == o.supported;
    }
};

// Receive settings. There is no transmit path anywhere in SDRInt.
struct TuneConfig {
    uint32_t sampleRate = 240000;
    uint32_t centerHz = 144490000;
    int gainTenthsDb = -1;   // -1 = automatic gain
    int ppm = 0;
};

using SampleCallback = std::function<void(const uint8_t* iq, size_t bytes)>;

class DeviceHandle {
public:
    virtual ~DeviceHandle() = default;   // closes the device
    virtual bool configure(const TuneConfig& cfg, QString* error) = 0;
    // Streams samples into cb until cancel() is called (returns 0) or the
    // device fails / disappears (returns a negative value). Blocking.
    virtual int readAsync(const SampleCallback& cb) = 0;
    // Thread-safe; makes a running readAsync() return.
    virtual void cancel() = 0;
    // Last resort for a dongle that stopped responding (no samples, and a
    // cancel that never completes): resets its USB connection so a blocked
    // readAsync() returns. Thread-safe.
    virtual void forceRelease() { cancel(); }
    // Retunes while readAsync() runs (scanning); called from another thread.
    // Samples already in flight still belong to the old frequency.
    virtual bool setCenterFrequency(uint32_t hz) { Q_UNUSED(hz); return false; }
};

class DeviceBackend {
public:
    virtual ~DeviceBackend() = default;
    virtual QString name() const = 0;
    // Lists attached receivers, including ones that cannot be opened.
    virtual QList<DongleInfo> enumerate() = 0;
    // Opens a receiver for receiving. Returns nullptr and sets error on failure.
    virtual std::unique_ptr<DeviceHandle> open(const QString& id, QString* error) = 0;
};

} // namespace sdrint::device

Q_DECLARE_METATYPE(sdrint::device::DongleInfo)
