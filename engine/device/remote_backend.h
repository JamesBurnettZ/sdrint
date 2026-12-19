// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Dongles on other computers, through remote-sdr running there (remote_net.h),
// and all dongles together: to the rest of sdrint they are the same.
#pragma once

#include "device/device_backend.h"
#include "device/remote_net.h"

#include <QHash>
#include <QMutex>
#include <memory>
#include <vector>

namespace sdrint::device {

struct RemoteSdr {
    QString address;    // host or host:port
    QString password;
    bool operator==(const RemoteSdr& o) const { return address == o.address && password == o.password; }
};

class RemoteBackend : public DeviceBackend {
public:
    RemoteBackend() = default;
    ~RemoteBackend() override;

    void setRemotes(const QList<RemoteSdr>& remotes);   // does not wait for any of them
    QString status(const QString& address) const;       // for people

    QString name() const override { return QStringLiteral("remote-sdr"); }
    QList<DongleInfo> enumerate() override;   // as they were a moment ago; never waits
    std::unique_ptr<DeviceHandle> open(const QString& id, QString* error) override;
    static bool isRemote(const QString& id) { return id.startsWith(QLatin1String("remote:")); }

    struct Remote;   // one computer, and the thread that keeps asking it

private:
    mutable QMutex m_mutex;
    std::vector<std::shared_ptr<Remote>> m_remotes;
};

// The dongles here, then those elsewhere.
class AllDongles : public DeviceBackend {
public:
    AllDongles(std::unique_ptr<DeviceBackend> local, std::unique_ptr<RemoteBackend> remote)
        : m_local(std::move(local)), m_remote(std::move(remote))
    {
    }
    QString name() const override { return m_local->name(); }
    QList<DongleInfo> enumerate() override { return m_local->enumerate() + m_remote->enumerate(); }
    std::unique_ptr<DeviceHandle> open(const QString& id, QString* error) override
    {
        return RemoteBackend::isRemote(id) ? m_remote->open(id, error) : m_local->open(id, error);
    }

private:
    std::unique_ptr<DeviceBackend> m_local;
    std::unique_ptr<RemoteBackend> m_remote;
};

} // namespace sdrint::device
