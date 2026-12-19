// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Test-only device backend with controllable failure modes.
#pragma once

#include "device/device_arbiter.h"
#include "device/device_backend.h"

#include <QElapsedTimer>
#include <QMutex>
#include <QThread>
#include <atomic>
#include <memory>

namespace sdrint::test {

using namespace sdrint::device;

class FakeBackend : public DeviceBackend {
public:
    struct Dev {
        bool present = true;
        bool open = false;
        qint64 busyUntilMs = 0;        // after close the device stays busy until then
        int releaseDelayMs = 0;        // simulated slow USB release after close
        bool neverRelease = false;     // device never becomes free again after a close
        std::shared_ptr<std::atomic<bool>> unplug = std::make_shared<std::atomic<bool>>(false);
        // wedged: streams nothing and ignores cancel() until forceRelease()
        std::shared_ptr<std::atomic<bool>> wedge = std::make_shared<std::atomic<bool>>(false);
        int resets = 0;
        int opens = 0;
    };

    explicit FakeBackend(int n)
    {
        m_clock.start();
        for (int i = 0; i < n; ++i)
            m_devs.append(Dev{});
    }

    QString name() const override { return QStringLiteral("Fake"); }

    QList<DongleInfo> enumerate() override
    {
        QMutexLocker l(&m_mutex);
        QList<DongleInfo> out;
        for (int i = 0; i < m_devs.size(); ++i) {
            if (!m_devs[i].present)
                continue;
            DongleInfo d;
            d.id = QStringLiteral("fake:%1").arg(i);
            d.index = i;
            d.name = QStringLiteral("Fake RTL2832U %1").arg(i);
            d.inUse = m_devs[i].open;
            out.append(d);
        }
        return out;
    }

    std::unique_ptr<DeviceHandle> open(const QString& id, QString* error) override;

    void closed(int i)
    {
        QMutexLocker l(&m_mutex);
        m_devs[i].open = false;
        m_devs[i].busyUntilMs = m_devs[i].neverRelease ? std::numeric_limits<qint64>::max()
                                                       : m_clock.elapsed() + m_devs[i].releaseDelayMs;
    }
    void setPresent(int i, bool p)
    {
        QMutexLocker l(&m_mutex);
        m_devs[i].present = p;
        if (!p)
            m_devs[i].unplug->store(true);
        else
            m_devs[i].busyUntilMs = 0;
    }
    void setReleaseDelay(int i, int ms)
    {
        QMutexLocker l(&m_mutex);
        m_devs[i].releaseDelayMs = ms;
    }
    void setNeverRelease(int i, bool v)
    {
        QMutexLocker l(&m_mutex);
        m_devs[i].neverRelease = v;
    }
    void setWedged(int i, bool w)
    {
        QMutexLocker l(&m_mutex);
        m_devs[i].wedge->store(w);
    }
    void reset(int i)   // a USB reset un-wedges the dongle
    {
        QMutexLocker l(&m_mutex);
        m_devs[i].resets++;
        m_devs[i].wedge->store(false);
    }
    int resets(int i)
    {
        QMutexLocker l(&m_mutex);
        return m_devs[i].resets;
    }
    int opens(int i)
    {
        QMutexLocker l(&m_mutex);
        return m_devs[i].opens;
    }
    bool isOpen(int i)
    {
        QMutexLocker l(&m_mutex);
        return m_devs[i].open;
    }

private:
    QMutex m_mutex;
    QList<Dev> m_devs;
    QElapsedTimer m_clock;
};

class FakeHandle : public DeviceHandle {
public:
    FakeHandle(FakeBackend* b, int i, std::shared_ptr<std::atomic<bool>> unplug, std::shared_ptr<std::atomic<bool>> wedge)
        : m_b(b), m_i(i), m_unplug(std::move(unplug)), m_wedge(std::move(wedge))
    {
    }
    ~FakeHandle() override { m_b->closed(m_i); }
    bool configure(const TuneConfig& c, QString*) override
    {
        m_cfg = c;
        return true;
    }
    int readAsync(const SampleCallback& cb) override
    {
        uint8_t buf[512];
        for (int k = 0; k < 512; ++k)
            buf[k] = uint8_t(m_i * 10 + 1);
        for (;;) {
            if (m_forced.load())
                return -1;   // transfers failed after the USB reset
            if (m_wedge->load()) {   // nothing arrives, cancel is ignored
                QThread::msleep(5);
                continue;
            }
            if (m_cancel.load())
                return 0;
            if (m_unplug->load())
                return -1;
            cb(buf, sizeof buf);
            QThread::msleep(5);
        }
    }
    void cancel() override { m_cancel.store(true); }
    void forceRelease() override
    {
        m_b->reset(m_i);
        m_forced.store(true);
    }

private:
    FakeBackend* m_b;
    int m_i;
    std::shared_ptr<std::atomic<bool>> m_unplug;
    std::shared_ptr<std::atomic<bool>> m_wedge;
    TuneConfig m_cfg;
    std::atomic<bool> m_cancel{false};
    std::atomic<bool> m_forced{false};
};

inline std::unique_ptr<DeviceHandle> FakeBackend::open(const QString& id, QString* error)
{
    QMutexLocker l(&m_mutex);
    const int i = id.mid(5).toInt();
    if (i < 0 || i >= m_devs.size() || !m_devs[i].present) {
        *error = QStringLiteral("not connected");
        return nullptr;
    }
    Dev& d = m_devs[i];
    if (d.open || m_clock.elapsed() < d.busyUntilMs) {
        *error = QStringLiteral("busy");
        return nullptr;
    }
    d.open = true;
    d.opens++;
    d.unplug->store(false);
    return std::make_unique<FakeHandle>(this, i, d.unplug, d.wedge);
}

// Sink that counts bytes and remembers the first byte (identifies the dongle).
class CountingSink : public SampleSink {
public:
    void onSamples(const uint8_t* p, size_t n) override
    {
        bytes.fetch_add(n);
        lastTag.store(p[0]);
    }
    std::atomic<quint64> bytes{0};
    std::atomic<int> lastTag{-1};
};

} // namespace sdrint::test
