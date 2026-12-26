// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// The running receive engine: dongles, collectors, controller, database and
// spectrum bus, wired together (adapted from SDRInt's AppContext, minus the
// desktop UI and the internet ADS-B feature).
#pragma once

#include "codec/codecs.h"
#include "collectors/adsb_collector.h"
#include "collectors/aprs_collector.h"
#include "collectors/lora_collector.h"
#include "collectors/mesh_collector.h"
#include "collectors/monitor_controller.h"
#include "collectors/radio_collectors.h"
#include "core/database.h"
#include "core/settings.h"
#include "device/device_arbiter.h"
#include "device/device_monitor.h"
#include "device/remote_backend.h"
#include "dsp/spectrum_tap.h"
#include "sim/sim_world.h"
#include "radio/radio_manager.h"

#include <QObject>
#include <memory>

namespace sdrint {

struct EngineOptions {
    bool simulate = false;
    int simulatedDongles = 1;
};

class Engine : public QObject {
    Q_OBJECT
public:
    explicit Engine(const EngineOptions& opts, QObject* parent = nullptr);
    ~Engine() override;

    void start();
    void shutdown();
    void applySettings();
    void saveSettings();

    // monitored (target) frequency of a source in Hz
    double targetHz(const QString& source) const;
    QList<Collector*> collectors() const;

    AppSettings settings;
    EngineOptions options;
    std::unique_ptr<device::DeviceBackend> backend;
    device::RemoteBackend* remotes = nullptr;   // part of backend; none when simulating
    device::DeviceArbiter* arbiter = nullptr;
    device::DeviceMonitor* deviceMonitor = nullptr;
    std::shared_ptr<AprsCollector> aprs;
    std::shared_ptr<AdsbCollector> adsb;
    std::shared_ptr<MeshCollector> mesh;
    std::shared_ptr<MeshcoreCollector> meshcore;
    std::shared_ptr<LoraCollector> lora;   // the LoRa tab
    std::shared_ptr<IsmCollector> ism;
    std::shared_ptr<UatCollector> uat;
    std::shared_ptr<Vdl2Collector> vdl2;
    MonitorController* controller = nullptr;
    DatabaseService* db = nullptr;
    dsp::SpectrumBus* bus = nullptr;
    std::shared_ptr<sim::SimWorld> world;
    radio::RadioManager* radio = nullptr;
    codec::Codecs* codecs = nullptr;   // AMBE+2, compiled from source on this computer

signals:
    void eventDecoded(const sdrint::Event& e);

private:
    bool m_shutDown = false;
};

} // namespace sdrint
