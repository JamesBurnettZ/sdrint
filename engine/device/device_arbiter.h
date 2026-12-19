// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#pragma once

#include "device/device_backend.h"

#include <QHash>
#include <QMutex>
#include <QObject>
#include <QPointer>
#include <QThread>
#include <QTimer>
#include <atomic>

namespace sdrint::device {

enum class OwnerState { Stopped, Starting, Switching, Running, Error };
QString ownerStateName(OwnerState s);

// Receives the sample stream of an open device (on the device's thread).
class SampleSink {
public:
    virtual ~SampleSink() = default;
    virtual void onStreamStart(const TuneConfig& cfg) { Q_UNUSED(cfg); }
    virtual void onSamples(const uint8_t* iq, size_t bytes) = 0;
    virtual void onStreamStop() {}
    // Called (on the device thread) before onStreamStart with a function that
    // retunes the running stream from any thread, and with an empty one before
    // the device closes. The function must not be used after that.
    virtual void attachRetuner(std::function<bool(uint32_t)> retune) { Q_UNUSED(retune); }
};

// One open device streaming to one owner, on its own thread: opens the
// device (retrying for a few seconds while the USB device is not yet
// released), configures it and runs the blocking asynchronous read until
// stopped or until the device disappears.
class DeviceSession : public QThread {
    Q_OBJECT
public:
    enum class Result { None, Cancelled, OpenFailed, ConfigFailed, Lost, Stalled };

    DeviceSession(DeviceBackend* backend, QString owner, QString deviceId, TuneConfig cfg,
                  std::shared_ptr<SampleSink> sink, int openTimeoutMs, QObject* parent = nullptr);
    ~DeviceSession() override;

    void requestStop();
    QString owner() const { return m_owner; }
    QString deviceId() const { return m_deviceId; }
    Result result() const { return m_result; }
    QString errorText() const { return m_error; }
    bool stopRequested() const { return m_stop.load(); }
    // Watchdog (called from the arbiter's thread).
    bool streaming() const { return m_streaming.load(); }
    qint64 msSinceSamples() const;     // while streaming
    qint64 msSinceStopRequest() const; // after requestStop()
    bool forced() const { return m_forced.load(); }
    // Resets the dongle (DeviceHandle::forceRelease); stalled = it stopped
    // sending samples (the session then ends with Result::Stalled).
    void forceRelease(bool stalled);

signals:
    void opened();

protected:
    void run() override;

private:
    DeviceBackend* m_backend;
    QString m_owner;
    QString m_deviceId;
    TuneConfig m_cfg;
    std::shared_ptr<SampleSink> m_sink;
    int m_openTimeoutMs;
    std::atomic<bool> m_stop{false};
    std::atomic<bool> m_streaming{false};
    std::atomic<bool> m_forced{false};
    std::atomic<bool> m_stalled{false};
    std::atomic<qint64> m_lastSampleMs{0};   // steady clock
    std::atomic<qint64> m_stopRequestMs{0};
    QMutex m_mutex;
    DeviceHandle* m_handle = nullptr;
    Result m_result = Result::None;
    QString m_error;
};

// Owns every open device and guarantees that one physical dongle has at most
// one owner (collector) at a time. Starting an owner on a dongle that is in
// use stops the current owner first ("stopped (dongle taken by X)"), waits
// for its thread to finish and the device to close, then opens the device
// for the new owner. Everything is asynchronous; the UI thread never blocks.
class DeviceArbiter : public QObject {
    Q_OBJECT
public:
    explicit DeviceArbiter(DeviceBackend* backend, QObject* parent = nullptr);
    ~DeviceArbiter() override;

    void setOpenTimeoutMs(int ms) { m_openTimeoutMs = ms; }
    void setReleaseTimeoutMs(int ms) { m_releaseTimeoutMs = ms; }
    // A dongle that sends no samples for this long while streaming, or does
    // not let go this long after a stop, has its USB connection reset.
    void setStallTimeoutMs(int stallMs, int stopMs)
    {
        m_stallMs = stallMs;
        m_stuckStopMs = stopMs;
    }
    static QString stalledMessage();
    DeviceBackend* backend() const { return m_backend; }

    void start(const QString& owner, const QString& deviceId, const TuneConfig& cfg,
               std::shared_ptr<SampleSink> sink);
    void stop(const QString& owner);
    void stopAll();
    // Blocks (with event processing) until no session runs; for shutdown.
    bool waitIdle(int timeoutMs);

    OwnerState state(const QString& owner) const;
    QString message(const QString& owner) const;
    QString deviceOf(const QString& owner) const;
    QString ownerOfDevice(const QString& deviceId) const;   // running/starting owner
    bool deviceBusy(const QString& deviceId) const;
    int sessionCount() const { return int(m_sessions.size()); }

signals:
    void stateChanged(const QString& owner, sdrint::device::OwnerState state, const QString& message);

private:
    struct OwnerRec {
        QString deviceId;
        TuneConfig cfg;
        std::shared_ptr<SampleSink> sink;
        OwnerState state = OwnerState::Stopped;
        QString message;
    };
    struct DeviceRec {
        QPointer<DeviceSession> session;
        QString pendingOwner;
        QTimer* releaseTimer = nullptr;
    };

    void setState(const QString& owner, OwnerState s, const QString& msg = QString());
    void launch(const QString& owner);
    void onSessionFinished(DeviceSession* s);
    void watchdog();
    DeviceRec& dev(const QString& id);

    DeviceBackend* m_backend;
    int m_openTimeoutMs = 4000;
    int m_releaseTimeoutMs = 5000;
    int m_stallMs = 5000;
    int m_stuckStopMs = 3000;
    QTimer m_watchdog;
    QHash<QString, OwnerRec> m_owners;
    QHash<QString, DeviceRec> m_devices;
    QList<DeviceSession*> m_sessions;
};

} // namespace sdrint::device

Q_DECLARE_METATYPE(sdrint::device::OwnerState)
