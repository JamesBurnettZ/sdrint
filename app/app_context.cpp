// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "app_context.h"

#include "core/app_paths.h"
#include "services/aircraft_update.h"
#include "services/airports.h"
#include "services/notifier.h"

#include <QTimer>

namespace sdrint::ui {

AppContext::AppContext(const EngineOptions& opts, QObject* parent) : QObject(parent)
{
    m_uptime.start();
    m_engine = std::make_unique<Engine>(opts);
    m_notifier = new services::Notifier(m_engine.get(), this);
    m_aircraftDb = new services::AircraftDbStore(AppPaths::dataDir(), this);
    m_airports = new services::AirportsStore(AppPaths::dataDir() + QStringLiteral("/airports.json"), this);

    connect(m_engine->db, &DatabaseService::stats, this, [this](qint64 total, qint64 lastMinute) {
        m_dbTotal = total;
        m_dbLastMinute = lastMinute;
        emit statsChanged();
    });
    m_statsTimer = new QTimer(this);
    connect(m_statsTimer, &QTimer::timeout, this, [this] { m_engine->db->requestStats(); });
    m_statsTimer->start(5000);
}

AppContext::~AppContext()
{
    shutdown();
}

void AppContext::start()
{
    m_engine->start();
    QTimer::singleShot(500, this, [this] { m_engine->db->requestStats(); });
}

void AppContext::shutdown()
{
    if (m_statsTimer)
        m_statsTimer->stop();
    if (m_engine)
        m_engine->shutdown();
}

void AppContext::settingsChanged()
{
    m_engine->saveSettings();
    m_engine->applySettings();
    emit settingsApplied();
}

} // namespace sdrint::ui
