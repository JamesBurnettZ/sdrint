// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "device/sim_backend.h"

#include <QDateTime>
#include <QThread>
#include <chrono>
#include <thread>
#include <vector>

namespace sdrint::device {

namespace {

class SimHandle : public DeviceHandle {
public:
    SimHandle(SimBackend* b, int index, std::unique_ptr<SampleGenerator> gen, std::shared_ptr<std::atomic<bool>> unplugged)
        : m_backend(b), m_index(index), m_gen(std::move(gen)), m_unplugged(std::move(unplugged))
    {
    }
    ~SimHandle() override { m_backend->release(m_index); }

    bool configure(const TuneConfig& cfg, QString*) override
    {
        m_cfg = cfg;
        m_center.store(cfg.centerHz);
        return true;
    }

    bool setCenterFrequency(uint32_t hz) override
    {
        m_center.store(hz);
        return true;
    }

    int readAsync(const SampleCallback& cb) override
    {
        // a cancel issued before the read started is honoured below
        // 25 blocks per second, like the real backend's transfer size
        const size_t pairs = std::max<size_t>(1024, m_cfg.sampleRate / 25);
        std::vector<uint8_t> buf(pairs * 2);
        using clock = std::chrono::steady_clock;
        auto next = clock::now();
        const auto period = std::chrono::microseconds(qint64(1e6 * double(pairs) / m_cfg.sampleRate));
        while (!m_cancel.load()) {
            if (m_unplugged->load())
                return -1;
            m_cfg.centerHz = m_center.load();
            m_gen->generate(m_cfg, buf.data(), pairs, QDateTime::currentMSecsSinceEpoch());
            cb(buf.data(), buf.size());
            next += period;
            const auto now = clock::now();
            if (next > now)
                std::this_thread::sleep_until(next);
            else if (now - next > std::chrono::seconds(1))
                next = now;   // fell behind (debugger, sleep): do not try to catch up
        }
        return 0;
    }

    void cancel() override { m_cancel.store(true); }

private:
    SimBackend* m_backend;
    int m_index;
    std::unique_ptr<SampleGenerator> m_gen;
    std::shared_ptr<std::atomic<bool>> m_unplugged;
    TuneConfig m_cfg;
    std::atomic<bool> m_cancel{false};
    std::atomic<uint32_t> m_center{0};
};

} // namespace

SimBackend::SimBackend(int count, GeneratorFactory factory) : m_count(count), m_factory(std::move(factory))
{
    m_present.fill(true, count);
    m_busy.fill(false, count);
    for (int i = 0; i < count; ++i)
        m_unplugged.append(std::make_shared<std::atomic<bool>>(false));
}

QList<DongleInfo> SimBackend::enumerate()
{
    QMutexLocker lock(&m_mutex);
    QList<DongleInfo> out;
    for (int i = 0; i < m_count; ++i) {
        if (!m_present[i])
            continue;
        DongleInfo d;
        d.id = QStringLiteral("sim:%1").arg(i + 1);
        d.index = i;
        d.name = QStringLiteral("Simulated RTL2832U");
        d.manufacturer = QStringLiteral("SDRInt");
        d.product = QStringLiteral("Simulated RTL-SDR #%1").arg(i + 1);
        d.serial = QStringLiteral("SIM%1").arg(i + 1, 5, 10, QLatin1Char('0'));
        d.vid = 0x0bda;
        d.pid = 0x2838;
        d.simulated = true;
        d.inUse = m_busy[i];
        out.append(d);
    }
    return out;
}

std::unique_ptr<DeviceHandle> SimBackend::open(const QString& id, QString* error)
{
    QMutexLocker lock(&m_mutex);
    bool ok = false;
    const int i = id.startsWith(QLatin1String("sim:")) ? id.mid(4).toInt(&ok) - 1 : -1;
    if (!ok || i < 0 || i >= m_count || !m_present[i]) {
        if (error)
            *error = QStringLiteral("The dongle is not connected");
        return nullptr;
    }
    if (m_busy[i]) {
        if (error)
            *error = QStringLiteral("The dongle is still busy");
        return nullptr;
    }
    m_busy[i] = true;
    m_unplugged[i]->store(false);
    return std::make_unique<SimHandle>(this, i, m_factory(i), m_unplugged[i]);
}

void SimBackend::setPresent(int index, bool present)
{
    QMutexLocker lock(&m_mutex);
    if (index < 0 || index >= m_count)
        return;
    m_present[index] = present;
    if (!present)
        m_unplugged[index]->store(true);
}

void SimBackend::release(int index)
{
    QMutexLocker lock(&m_mutex);
    if (index >= 0 && index < m_count)
        m_busy[index] = false;
}

} // namespace sdrint::device
