// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Logic behind the Monitor control panel and the Collectors tab buttons
// (no widgets, so it can be tested without hardware or a window).
//
//  - No dongle:            buttons disabled.
//  - Every source button is an on/off toggle. Selected sources that share a
//    dongle take turns on it, alternateSeconds() each ("alternating").
//  - Exclusive mode:       one dongle, or both collectors assigned to the same
//                          dongle: one button per source ("APRS", "ADS-B", ...) + "Stop",
//                          the selected ones alternate; Stop turns everything off.
//  - Independent mode:     two or more dongles with different assignments:
//                          toggles + Start all / Stop all; each dongle alternates
//                          between the selected sources assigned to it.
#pragma once

#include "collectors/collector.h"
#include "device/device_arbiter.h"

#include <QHash>
#include <QObject>
#include <QTimer>

namespace sdrint {

enum class PanelMode { NoDongle, Exclusive, Independent };

struct SourceStatus {
    device::OwnerState state = device::OwnerState::Stopped;
    QString message;
    QString deviceId;
    QString deviceName;
    bool canResume = false;   // stopped by an unplug, and the dongle is back
    bool wanted = false;      // the user wants it running
};

class MonitorController : public QObject {
    Q_OBJECT
public:
    MonitorController(device::DeviceArbiter* arbiter, QObject* parent = nullptr);

    void addCollector(Collector* c, std::shared_ptr<device::SampleSink> sink);
    QStringList sources() const { return m_order; }
    Collector* collector(const QString& source) const;

    // devices / assignments
    void setDevices(const QList<device::DongleInfo>& devices);
    QList<device::DongleInfo> devices() const { return m_devices; }
    int dongleCount() const;   // openable dongles
    void setPreferredDevice(const QString& source, const QString& deviceId);
    QString assignedDevice(const QString& source) const;
    PanelMode mode() const;

    // actions
    void monitor(const QString& source);   // this source only on its dongle (unselects the others there)
    void toggle(const QString& source);    // select / unselect (the panel buttons)
    void start(const QString& source);     // select and put on air now (others on the dongle keep their turn)
    void stop(const QString& source);
    void startAll();                       // select every source
    void stopAll();
    void resume(const QString& source);
    // re-start running collectors after settings changed
    void restartRunning();
    void restart(const QString& source);   // if it is on air

    SourceStatus status(const QString& source) const;
    bool isActive(const QString& source) const;   // starting, switching or running
    QString activeExclusive() const;              // exclusive mode: active source or empty
    QStringList activeSources() const;            // on air (or starting) right now
    bool isSelected(const QString& source) const; // turned on by the user (on air or waiting for its turn)
    bool isWaiting(const QString& source) const;  // selected, but another source has the dongle
    QStringList selectedSources() const;
    bool alternating() const;                     // some dongle is shared by selected sources
    void setAlternateSeconds(int s);
    int alternateSeconds() const { return m_dwellMs / 1000; }
    void setAlternateIntervalMsForTest(int ms) { m_dwellMs = ms; }
    QString statusBarText() const;
    QString dongleSummary() const;

    void setRetryEnabled(bool on) { m_retry = on; }

signals:
    void changed();
    void modeChanged(sdrint::PanelMode mode);

private:
    void onOwnerState(const QString& owner, device::OwnerState s, const QString& msg);
    void autoAssign();
    void scheduleRetry(const QString& source);
    QString sourceOfOwner(const QString& owner) const;
    bool devicePresent(const QString& id) const;
    QStringList selectedOn(const QString& deviceId) const;
    void putOnAir(const QString& source);
    void updateRotation(const QString& deviceId);
    void rotate(const QString& deviceId);
    void refreshRotations();

    struct Entry {
        Collector* collector = nullptr;
        std::shared_ptr<device::SampleSink> sink;
        QString preferred;
        QString assigned;
        bool wanted = false;
        bool lostDevice = false;
        QString lostDeviceId;
        int retryDelayMs = 2000;
        QTimer* retryTimer = nullptr;
    };

    device::DeviceArbiter* m_arb;
    QStringList m_order;
    QHash<QString, Entry> m_entries;
    QList<device::DongleInfo> m_devices;
    PanelMode m_lastMode = PanelMode::NoDongle;
    bool m_retry = true;
    int m_dwellMs = 20000;
    QHash<QString, QTimer*> m_rotate;    // device -> turn timer
    QHash<QString, QString> m_onAir;     // device -> source that has it
};

} // namespace sdrint
