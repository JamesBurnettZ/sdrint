// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Everything the windows share: the receive engine, the optional online
// services (all off until the user turns them on in Settings) and a few
// counters for the status displays.
#pragma once

#include "engine.h"

#include <QElapsedTimer>
#include <QObject>
#include <QTimer>
#include <memory>

namespace sdrint::services {
class Notifier;
class AircraftDbStore;
class AirportsStore;
}

namespace sdrint::ui {

class AppContext : public QObject {
    Q_OBJECT
public:
    explicit AppContext(const EngineOptions& opts, QObject* parent = nullptr);
    ~AppContext() override;

    void start();
    void shutdown();

    Engine* engine() const { return m_engine.get(); }
    AppSettings& settings() const { return m_engine->settings; }
    // Settings changed: saves them and applies them to the engine and the UI.
    void settingsChanged();

    services::Notifier* notifier() const { return m_notifier; }
    services::AircraftDbStore* aircraftDb() const { return m_aircraftDb; }
    services::AirportsStore* airports() const { return m_airports; }

    qint64 uptimeSec() const { return m_uptime.elapsed() / 1000; }
    qint64 dbTotal() const { return m_dbTotal; }
    qint64 dbLastMinute() const { return m_dbLastMinute; }
    bool simulated() const { return m_engine->options.simulate; }

signals:
    void settingsApplied();
    void statsChanged();

private:
    std::unique_ptr<Engine> m_engine;
    services::Notifier* m_notifier = nullptr;
    services::AircraftDbStore* m_aircraftDb = nullptr;
    services::AirportsStore* m_airports = nullptr;
    QElapsedTimer m_uptime;
    QTimer* m_statsTimer = nullptr;
    qint64 m_dbTotal = 0;
    qint64 m_dbLastMinute = 0;
};

} // namespace sdrint::ui
