// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "device/device_monitor.h"

namespace sdrint::device {

class DeviceMonitor::Worker : public QObject {
    Q_OBJECT
public:
    Worker(DeviceBackend* b, int interval) : m_backend(b), m_interval(interval) {}
public slots:
    void begin()
    {
        m_timer = new QTimer(this);
        m_timer->setInterval(m_interval);
        connect(m_timer, &QTimer::timeout, this, &Worker::scan);
        m_timer->start();
        scan();
    }
    void scan() { emit result(m_backend->enumerate()); }
    void end()
    {
        if (m_timer)
            m_timer->stop();
    }
signals:
    void result(const QList<sdrint::device::DongleInfo>& list);

private:
    DeviceBackend* m_backend;
    int m_interval;
    QTimer* m_timer = nullptr;
};

DeviceMonitor::DeviceMonitor(DeviceBackend* backend, int intervalMs, QObject* parent)
    : QObject(parent), m_backend(backend), m_interval(intervalMs)
{
    qRegisterMetaType<DongleInfo>();
    qRegisterMetaType<QList<DongleInfo>>();
    m_worker = new Worker(backend, intervalMs);
    m_worker->moveToThread(&m_thread);
    connect(&m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(m_worker, &Worker::result, this, &DeviceMonitor::onResult);
    m_thread.setObjectName(QStringLiteral("SDRInt device monitor"));
}

DeviceMonitor::~DeviceMonitor() { stop(); }

void DeviceMonitor::stop()
{
    if (m_thread.isRunning()) {
        QMetaObject::invokeMethod(m_worker, "end", Qt::BlockingQueuedConnection);
        m_thread.quit();
        m_thread.wait();
    }
}

void DeviceMonitor::start()
{
    if (m_thread.isRunning())
        return;
    m_thread.start();
    QMetaObject::invokeMethod(m_worker, "begin", Qt::QueuedConnection);
}

void DeviceMonitor::rescan()
{
    if (!m_thread.isRunning()) {
        onResult(m_backend->enumerate());
        return;
    }
    QMetaObject::invokeMethod(m_worker, "scan", Qt::QueuedConnection);
}

void DeviceMonitor::onResult(const QList<DongleInfo>& list)
{
    const bool first = !m_scanned;
    m_scanned = true;
    emit scanned(list);
    bool changed = first || list.size() != m_devices.size();
    for (int i = 0; !changed && i < list.size(); ++i)
        changed = !(list[i] == m_devices[i]);
    m_devices = list;
    if (changed)
        emit devicesChanged(list);
}

} // namespace sdrint::device

#include "device_monitor.moc"
