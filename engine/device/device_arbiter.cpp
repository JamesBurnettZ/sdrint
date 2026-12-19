// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "device/device_arbiter.h"

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QElapsedTimer>

#include <chrono>

namespace sdrint::device {

QString ownerStateName(OwnerState s)
{
    switch (s) {
    case OwnerState::Stopped: return QStringLiteral("stopped");
    case OwnerState::Starting: return QStringLiteral("starting");
    case OwnerState::Switching: return QStringLiteral("switching");
    case OwnerState::Running: return QStringLiteral("running");
    case OwnerState::Error: return QStringLiteral("error");
    }
    return {};
}

namespace {
qint64 steadyMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}
} // namespace

// ------------------------------------------------------------ DeviceSession

DeviceSession::DeviceSession(DeviceBackend* backend, QString owner, QString deviceId, TuneConfig cfg,
                             std::shared_ptr<SampleSink> sink, int openTimeoutMs, QObject* parent)
    : QThread(parent), m_backend(backend), m_owner(std::move(owner)), m_deviceId(std::move(deviceId)),
      m_cfg(cfg), m_sink(std::move(sink)), m_openTimeoutMs(openTimeoutMs)
{
    setObjectName(QStringLiteral("SDRInt device %1").arg(m_deviceId));
}

DeviceSession::~DeviceSession()
{
    requestStop();
    wait();
}

void DeviceSession::requestStop()
{
    if (!m_stop.exchange(true))
        m_stopRequestMs.store(steadyMs());
    QMutexLocker lock(&m_mutex);
    if (m_handle)
        m_handle->cancel();
}

qint64 DeviceSession::msSinceSamples() const { return steadyMs() - m_lastSampleMs.load(); }

qint64 DeviceSession::msSinceStopRequest() const { return m_stop.load() ? steadyMs() - m_stopRequestMs.load() : 0; }

void DeviceSession::forceRelease(bool stalled)
{
    if (m_forced.exchange(true))
        return;
    m_stalled.store(stalled);
    QMutexLocker lock(&m_mutex);
    if (m_handle)
        m_handle->forceRelease();
}

void DeviceSession::run()
{
    QElapsedTimer t;
    t.start();
    std::unique_ptr<DeviceHandle> handle;
    QString err;
    int delay = 100;
    while (!m_stop.load()) {
        handle = m_backend->open(m_deviceId, &err);
        if (handle)
            break;
        if (t.elapsed() >= m_openTimeoutMs) {
            m_result = Result::OpenFailed;
            m_error = err;
            return;
        }
        msleep(ulong(delay));
        delay = std::min(delay * 2, 500);   // retry while the USB device is released
    }
    if (m_stop.load()) {
        m_result = Result::Cancelled;
        return;
    }
    if (!handle->configure(m_cfg, &err)) {
        m_result = Result::ConfigFailed;
        m_error = err;
        return;
    }
    {
        QMutexLocker lock(&m_mutex);
        m_handle = handle.get();
    }
    if (m_stop.load())
        handle->cancel();
    emit opened();
    if (m_sink) {
        m_sink->attachRetuner([this](uint32_t hz) {
            QMutexLocker lock(&m_mutex);
            return m_handle && m_handle->setCenterFrequency(hz);
        });
        m_sink->onStreamStart(m_cfg);
    }
    std::shared_ptr<SampleSink> sink = m_sink;
    m_lastSampleMs.store(steadyMs());
    m_streaming.store(true);
    const int r = handle->readAsync([this, sink](const uint8_t* p, size_t n) {
        if (n)
            m_lastSampleMs.store(steadyMs(), std::memory_order_relaxed);
        if (sink)
            sink->onSamples(p, n);
    });
    m_streaming.store(false);
    if (m_sink)
        m_sink->attachRetuner({});
    {
        QMutexLocker lock(&m_mutex);
        m_handle = nullptr;
    }
    handle.reset();   // closes the device
    if (m_sink)
        m_sink->onStreamStop();
    if (m_stalled.load() && !m_stop.load()) {
        m_result = Result::Stalled;
        m_error = DeviceArbiter::stalledMessage();
    } else if (r == 0 || m_stop.load()) {
        m_result = Result::Cancelled;
    } else {
        m_result = Result::Lost;
        m_error = QStringLiteral("The dongle was disconnected or stopped responding");
    }
}

// ------------------------------------------------------------ DeviceArbiter

DeviceArbiter::DeviceArbiter(DeviceBackend* backend, QObject* parent) : QObject(parent), m_backend(backend)
{
    qRegisterMetaType<OwnerState>();
    m_watchdog.setInterval(1000);
    connect(&m_watchdog, &QTimer::timeout, this, &DeviceArbiter::watchdog);
    m_watchdog.start();
}

QString DeviceArbiter::stalledMessage()
{
    return QStringLiteral("The dongle stopped sending samples; it was reset and will restart");
}

// Some dongles stop delivering samples after hours of streaming, without an
// error, and then also ignore a cancel. Only a USB reset (like unplugging it)
// brings them back.
void DeviceArbiter::watchdog()
{
    for (DeviceSession* s : std::as_const(m_sessions)) {
        if (s->forced() || s->isFinished())
            continue;
        if (s->stopRequested()) {
            if (s->msSinceStopRequest() > m_stuckStopMs) {
                qWarning("sdrint: %s did not let go of the dongle; resetting its USB connection",
                         qPrintable(s->owner()));
                s->forceRelease(false);
            }
        } else if (s->streaming() && s->msSinceSamples() > m_stallMs) {
            qWarning("sdrint: no samples from the dongle for %s for %lld s; resetting its USB connection",
                     qPrintable(s->owner()), s->msSinceSamples() / 1000);
            s->forceRelease(true);
        }
    }
}

DeviceArbiter::~DeviceArbiter()
{
    for (DeviceSession* s : std::as_const(m_sessions)) {
        s->disconnect(this);
        s->requestStop();
    }
    for (DeviceSession* s : std::as_const(m_sessions)) {
        if (!s->wait(3000))
            s->terminate();
        delete s;
    }
    m_sessions.clear();
}

DeviceArbiter::DeviceRec& DeviceArbiter::dev(const QString& id)
{
    auto it = m_devices.find(id);
    if (it == m_devices.end()) {
        it = m_devices.insert(id, DeviceRec{});
        auto* t = new QTimer(this);
        t->setSingleShot(true);
        it->releaseTimer = t;
        connect(t, &QTimer::timeout, this, [this, id] {
            DeviceRec& d = m_devices[id];
            if (d.pendingOwner.isEmpty() || !d.session)
                return;
            const QString pending = d.pendingOwner;
            const QString holder = d.session->owner();
            d.pendingOwner.clear();
            setState(pending, OwnerState::Error,
                     QStringLiteral("The dongle was not released by %1; try again in a moment").arg(holder));
        });
    }
    return it.value();
}

void DeviceArbiter::setState(const QString& owner, OwnerState s, const QString& msg)
{
    OwnerRec& o = m_owners[owner];
    if (o.state == s && o.message == msg)
        return;
    o.state = s;
    o.message = msg;
    emit stateChanged(owner, s, msg);
}

void DeviceArbiter::start(const QString& owner, const QString& deviceId, const TuneConfig& cfg,
                          std::shared_ptr<SampleSink> sink)
{
    OwnerRec& o = m_owners[owner];
    // already running on another device, or with other settings: stop that first
    if (!o.deviceId.isEmpty() && (o.deviceId != deviceId || o.state == OwnerState::Error))
        stop(owner);
    o.deviceId = deviceId;
    o.cfg = cfg;
    o.sink = std::move(sink);

    DeviceRec& d = dev(deviceId);
    if (d.session && d.session->owner() == owner && !d.session->stopRequested())
        return;   // already starting/running for this owner

    if (d.session) {
        const QString holder = d.session->owner();
        if (holder != owner && !d.session->stopRequested()) {
            setState(holder, OwnerState::Stopped, QStringLiteral("stopped (dongle taken by %1)").arg(owner));
            m_owners[holder].deviceId.clear();
        }
        d.session->requestStop();
        if (!d.pendingOwner.isEmpty() && d.pendingOwner != owner)
            setState(d.pendingOwner, OwnerState::Stopped,
                     QStringLiteral("stopped (dongle taken by %1)").arg(owner));
        d.pendingOwner = owner;
        setState(owner, OwnerState::Switching, QStringLiteral("Switching..."));
        d.releaseTimer->start(m_releaseTimeoutMs);
        return;
    }
    if (!d.pendingOwner.isEmpty() && d.pendingOwner != owner)
        setState(d.pendingOwner, OwnerState::Stopped, QStringLiteral("stopped (dongle taken by %1)").arg(owner));
    d.pendingOwner.clear();
    launch(owner);
}

void DeviceArbiter::launch(const QString& owner)
{
    OwnerRec& o = m_owners[owner];
    DeviceRec& d = dev(o.deviceId);
    auto* s = new DeviceSession(m_backend, owner, o.deviceId, o.cfg, o.sink, m_openTimeoutMs);
    d.session = s;
    m_sessions.append(s);
    setState(owner, OwnerState::Starting, QStringLiteral("Opening the dongle..."));
    connect(s, &DeviceSession::opened, this, [this, s] {
        if (s->stopRequested())
            return;
        setState(s->owner(), OwnerState::Running, QString());
    }, Qt::QueuedConnection);
    connect(s, &QThread::finished, this, [this, s] { onSessionFinished(s); }, Qt::QueuedConnection);
    s->start();
}

void DeviceArbiter::onSessionFinished(DeviceSession* s)
{
    m_sessions.removeAll(s);
    const QString owner = s->owner();
    const QString devId = s->deviceId();
    DeviceRec& d = dev(devId);
    if (d.session == s)
        d.session = nullptr;
    OwnerRec& o = m_owners[owner];
    const bool stillMine = o.deviceId == devId;
    switch (s->result()) {
    case DeviceSession::Result::OpenFailed:
    case DeviceSession::Result::ConfigFailed:
        if (stillMine && !s->stopRequested())
            setState(owner, OwnerState::Error, s->errorText());
        break;
    case DeviceSession::Result::Lost:
    case DeviceSession::Result::Stalled:
        if (stillMine)
            setState(owner, OwnerState::Error, s->errorText());
        break;
    case DeviceSession::Result::Cancelled:
    case DeviceSession::Result::None:
        if (stillMine && o.state != OwnerState::Error && o.state != OwnerState::Switching)
            setState(owner, OwnerState::Stopped, o.message.startsWith(QLatin1String("stopped")) ? o.message : QString());
        break;
    }
    s->deleteLater();

    if (!d.pendingOwner.isEmpty()) {
        const QString next = d.pendingOwner;
        d.pendingOwner.clear();
        d.releaseTimer->stop();
        launch(next);
    }
}

void DeviceArbiter::stop(const QString& owner)
{
    auto it = m_owners.find(owner);
    if (it == m_owners.end())
        return;
    OwnerRec& o = it.value();
    if (!o.deviceId.isEmpty()) {
        DeviceRec& d = dev(o.deviceId);
        if (d.pendingOwner == owner) {
            d.pendingOwner.clear();
            d.releaseTimer->stop();
        }
        if (d.session && d.session->owner() == owner)
            d.session->requestStop();
    }
    o.deviceId.clear();
    setState(owner, OwnerState::Stopped, QString());
}

void DeviceArbiter::stopAll()
{
    const QStringList owners = m_owners.keys();
    for (const QString& o : owners)
        stop(o);
}

bool DeviceArbiter::waitIdle(int timeoutMs)
{
    QDeadlineTimer dl(timeoutMs);
    while (!m_sessions.isEmpty() && !dl.hasExpired()) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
    }
    return m_sessions.isEmpty();
}

OwnerState DeviceArbiter::state(const QString& owner) const
{
    return m_owners.value(owner).state;
}

QString DeviceArbiter::message(const QString& owner) const
{
    return m_owners.value(owner).message;
}

QString DeviceArbiter::deviceOf(const QString& owner) const
{
    return m_owners.value(owner).deviceId;
}

QString DeviceArbiter::ownerOfDevice(const QString& deviceId) const
{
    auto it = m_devices.constFind(deviceId);
    if (it == m_devices.cend())
        return {};
    if (!it->pendingOwner.isEmpty())
        return it->pendingOwner;
    if (it->session && !it->session->stopRequested())
        return it->session->owner();
    return {};
}

bool DeviceArbiter::deviceBusy(const QString& deviceId) const
{
    auto it = m_devices.constFind(deviceId);
    return it != m_devices.cend() && it->session;
}

} // namespace sdrint::device
