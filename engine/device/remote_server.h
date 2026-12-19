// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// What remote-sdr does: lends the dongles of this computer to sdrint on
// others. A dongle is only opened while a client receives from it, and has one
// client at a time. See remote_net.h for what is said.
#pragma once

#include "device/device_backend.h"
#include "device/remote_net.h"

#include <QElapsedTimer>
#include <QHash>
#include <QJsonArray>
#include <functional>
#include <list>
#include <memory>
#include <thread>

namespace sdrint::device {

class RemoteServer {
public:
    struct Options {
        QString name;       // of this computer, for people
        QString password;   // empty: anyone who can reach it may use it
        QString address;    // to listen on; empty: all
        quint16 port = net::kDefaultPort;
        QString version;
    };
    using Log = std::function<void(const QString&)>;   // from any thread

    RemoteServer(DeviceBackend* backend, Options options, Log log);
    ~RemoteServer();
    RemoteServer(const RemoteServer&) = delete;
    RemoteServer& operator=(const RemoteServer&) = delete;

    bool start(QString* error);
    void stop();   // ends all connections and waits for them
    quint16 port() const { return m_listener.port(); }

private:
    struct Client {
        explicit Client(net::Socket s) : connection(s) {}
        net::Connection connection;
        std::atomic<bool> done{false};
        std::thread thread;
    };
    void acceptLoop();
    void serve(net::Connection& c);
    void receiveFrom(net::Connection& c, const QString& peer, const QString& id);
    QJsonArray list();
    void say(const QString& s) const;

    DeviceBackend* m_backend;
    const Options m_options;
    const Log m_log;
    net::Listener m_listener;
    std::thread m_accept;
    std::list<std::unique_ptr<Client>> m_clients;   // of the accepting thread

    QMutex m_mutex;
    QList<DongleInfo> m_dongles;
    QElapsedTimer m_listed;
    QHash<QString, QString> m_users;   // dongle -> address
};

} // namespace sdrint::device
