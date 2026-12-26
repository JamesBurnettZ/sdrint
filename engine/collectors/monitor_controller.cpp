// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "collectors/monitor_controller.h"

#include <QHash>

namespace sdrint {

using device::OwnerState;

MonitorController::MonitorController(device::DeviceArbiter* arbiter, QObject* parent)
    : QObject(parent), m_arb(arbiter)
{
    connect(m_arb, &device::DeviceArbiter::stateChanged, this, &MonitorController::onOwnerState);
}

void MonitorController::addCollector(Collector* c, std::shared_ptr<device::SampleSink> sink)
{
    Entry e;
    e.collector = c;
    e.sink = std::move(sink);
    e.retryTimer = new QTimer(this);
    e.retryTimer->setSingleShot(true);
    const QString src = c->source();
    connect(e.retryTimer, &QTimer::timeout, this, [this, src] {
        Entry& en = m_entries[src];
        if (!en.wanted || isActive(src))
            return;
        if (devicePresent(en.assigned))
            start(src);
        else
            scheduleRetry(src);   // e.g. still re-enumerating after a USB reset
    });
    m_entries.insert(src, e);
    m_order.append(src);
    autoAssign();
}

Collector* MonitorController::collector(const QString& source) const
{
    return m_entries.value(source).collector;
}

int MonitorController::dongleCount() const
{
    int n = 0;
    for (const auto& d : m_devices)
        n += d.openable ? 1 : 0;
    return n;
}

bool MonitorController::devicePresent(const QString& id) const
{
    for (const auto& d : m_devices)
        if (d.id == id && d.openable)
            return true;
    return false;
}

void MonitorController::setDevices(const QList<device::DongleInfo>& devices)
{
    m_devices = devices;
    // A dongle SDRInt itself has open can never be "in use by another
    // program": never let a failed probe of our own dongle disable the panel.
    for (device::DongleInfo& d : m_devices) {
        if (!d.openable && m_arb->deviceBusy(d.id)) {
            d.openable = true;
            d.inUse = true;
            d.problem.clear();
        }
    }
    autoAssign();
    refreshRotations();
    const PanelMode m = mode();
    if (m != m_lastMode) {
        m_lastMode = m;
        emit modeChanged(m);
    }
    emit changed();
}

void MonitorController::setPreferredDevice(const QString& source, const QString& deviceId)
{
    if (!m_entries.contains(source))
        return;
    m_entries[source].preferred = deviceId;
    autoAssign();
    refreshRotations();
    const PanelMode m = mode();
    if (m != m_lastMode) {
        m_lastMode = m;
        emit modeChanged(m);
    }
    emit changed();
}

void MonitorController::autoAssign()
{
    QStringList ids;
    for (const auto& d : m_devices)
        if (d.openable)
            ids << d.id;
    if (ids.isEmpty()) {
        // keep the last assignment so a replugged dongle is picked up again
        return;
    }
    // First the sources that keep their dongle (running) or were given one
    // in Settings, then the automatic ones: each takes a free dongle if there
    // is one, else joins the dongle already shared by the most sources, so a
    // dongle given to one receiver (ADS-B, say) keeps it to itself.
    QHash<QString, int> load;
    QStringList automatic;
    for (const QString& src : std::as_const(m_order)) {
        Entry& e = m_entries[src];
        if (isActive(src) && ids.contains(e.assigned)) {
            ++load[e.assigned];
        } else if (!e.preferred.isEmpty() && ids.contains(e.preferred)) {
            e.assigned = e.preferred;
            ++load[e.assigned];
        } else {
            automatic << src;
        }
    }
    for (const QString& src : std::as_const(automatic)) {
        Entry& e = m_entries[src];
        QString pick;
        for (const QString& id : ids)
            if (load.value(id) == 0) {
                pick = id;
                break;
            }
        if (pick.isEmpty()) {
            pick = ids.first();
            for (const QString& id : ids)
                if (load.value(id) > load.value(pick))
                    pick = id;
        }
        e.assigned = pick;
        ++load[pick];
    }
}

QString MonitorController::assignedDevice(const QString& source) const
{
    return m_entries.value(source).assigned;
}

PanelMode MonitorController::mode() const
{
    if (dongleCount() == 0)
        return PanelMode::NoDongle;
    // Exclusive: every source shares one dongle (one source at a time).
    // Independent: sources are spread over two or more dongles; sources that
    // share a dongle still exclude each other through the arbiter.
    QSet<QString> used;
    for (const QString& src : m_order)
        used.insert(m_entries.value(src).assigned);
    return used.size() <= 1 ? PanelMode::Exclusive : PanelMode::Independent;
}

QStringList MonitorController::selectedOn(const QString& deviceId) const
{
    QStringList out;
    for (const QString& s : m_order) {
        const Entry& e = m_entries[s];
        if (e.wanted && e.assigned == deviceId)
            out << s;
    }
    return out;
}

void MonitorController::putOnAir(const QString& source)
{
    Entry& e = m_entries[source];
    e.wanted = true;
    e.lostDevice = false;
    m_onAir[e.assigned] = source;
    m_arb->start(e.collector->name(), e.assigned, e.collector->tuneConfig(), e.sink);
}

void MonitorController::updateRotation(const QString& deviceId)
{
    QTimer*& t = m_rotate[deviceId];
    if (!t) {
        t = new QTimer(this);
        connect(t, &QTimer::timeout, this, [this, deviceId] { rotate(deviceId); });
    }
    if (m_dwellMs > 0 && selectedOn(deviceId).size() >= 2) {
        t->start(m_dwellMs);   // (re)start: the source that just went on air gets a full turn
    } else {
        t->stop();
    }
}

void MonitorController::refreshRotations()
{
    QSet<QString> devs;
    for (auto it = m_rotate.cbegin(); it != m_rotate.cend(); ++it)
        devs.insert(it.key());
    for (const QString& s : std::as_const(m_order))
        devs.insert(m_entries[s].assigned);
    for (const QString& d : std::as_const(devs)) {
        const bool should = m_dwellMs > 0 && selectedOn(d).size() >= 2;
        QTimer* t = m_rotate.value(d);
        if (should != (t && t->isActive()))
            updateRotation(d);
    }
}

void MonitorController::rotate(const QString& deviceId)
{
    const QStringList sel = selectedOn(deviceId);
    if (sel.size() < 2 || !devicePresent(deviceId)) {
        updateRotation(deviceId);
        return;
    }
    const int i = int(sel.indexOf(m_onAir.value(deviceId)));
    putOnAir(sel[(i + 1) % sel.size()]);
    emit changed();
}

void MonitorController::start(const QString& source)
{
    auto it = m_entries.find(source);
    if (it == m_entries.end() || mode() == PanelMode::NoDongle)
        return;
    if (!devicePresent(it->assigned))
        return;
    // other selected sources on this dongle stay selected and take turns
    putOnAir(source);
    updateRotation(it->assigned);
    emit changed();
}

void MonitorController::stop(const QString& source)
{
    auto it = m_entries.find(source);
    if (it == m_entries.end())
        return;
    const QString dev = it->assigned;
    it->wanted = false;
    it->lostDevice = false;
    it->retryTimer->stop();
    it->retryDelayMs = 2000;
    m_arb->stop(it->collector->name());
    // the dongle goes to the next selected source, if any
    if (m_onAir.value(dev) == source) {
        m_onAir.remove(dev);
        const QStringList rest = selectedOn(dev);
        if (!rest.isEmpty() && devicePresent(dev))
            putOnAir(rest.first());
    }
    updateRotation(dev);
    emit changed();
}

void MonitorController::monitor(const QString& source)
{
    // only this source on its dongle
    auto it = m_entries.find(source);
    if (it == m_entries.end())
        return;
    for (const QString& other : std::as_const(m_order)) {
        Entry& o = m_entries[other];
        if (other != source && o.assigned == it->assigned) {
            o.wanted = false;
            o.retryTimer->stop();
        }
    }
    start(source);
}

void MonitorController::toggle(const QString& source)
{
    if (isSelected(source) || isActive(source))
        stop(source);
    else
        start(source);
}

void MonitorController::startAll()
{
    // select every source; sources sharing a dongle take turns
    QSet<QString> devices;
    for (const QString& s : std::as_const(m_order)) {
        Entry& e = m_entries[s];
        if (!devicePresent(e.assigned) || s == QLatin1String("lora"))   // the LoRa tab is started on its tab
            continue;
        e.wanted = true;
        devices.insert(e.assigned);
    }
    for (const QString& dev : std::as_const(devices)) {
        const QString cur = m_onAir.value(dev);
        if (cur.isEmpty() || !isActive(cur))
            putOnAir(selectedOn(dev).first());
        updateRotation(dev);
    }
    emit changed();
}

void MonitorController::stopAll()
{
    for (const QString& s : std::as_const(m_order)) {
        Entry& e = m_entries[s];
        e.wanted = false;
        e.lostDevice = false;
        e.retryTimer->stop();
        e.retryDelayMs = 2000;
    }
    for (QTimer* t : std::as_const(m_rotate))
        t->stop();
    m_onAir.clear();
    for (const QString& s : std::as_const(m_order))
        m_arb->stop(m_entries[s].collector->name());
    emit changed();
}
void MonitorController::resume(const QString& source)
{
    auto it = m_entries.find(source);
    if (it == m_entries.end())
        return;
    if (it->lostDevice && devicePresent(it->lostDeviceId))
        it->assigned = it->lostDeviceId;
    start(source);
}

void MonitorController::restartRunning()
{
    for (const QString& s : std::as_const(m_order))
        restart(s);
}

void MonitorController::restart(const QString& source)
{
    if (!m_entries.contains(source) || !isActive(source))
        return;
    Entry& e = m_entries[source];
    m_arb->stop(e.collector->name());
    e.wanted = true;
    QTimer::singleShot(300, this, [this, source] {
        if (m_entries[source].wanted)   // not stopped by the user meanwhile
            start(source);
    });
}

SourceStatus MonitorController::status(const QString& source) const
{
    SourceStatus st;
    auto it = m_entries.constFind(source);
    if (it == m_entries.cend())
        return st;
    const QString owner = it->collector->name();
    st.state = m_arb->state(owner);
    st.message = m_arb->message(owner);
    st.deviceId = it->assigned;
    for (const auto& d : m_devices)
        if (d.id == it->assigned)
            st.deviceName = d.displayName();
    st.wanted = it->wanted;
    st.canResume = st.state == OwnerState::Error && it->lostDevice && devicePresent(it->lostDeviceId);
    return st;
}

bool MonitorController::isActive(const QString& source) const
{
    auto it = m_entries.constFind(source);
    if (it == m_entries.cend())
        return false;
    const OwnerState s = m_arb->state(it->collector->name());
    return s == OwnerState::Running || s == OwnerState::Starting || s == OwnerState::Switching;
}

QString MonitorController::activeExclusive() const
{
    for (const QString& s : m_order)
        if (isActive(s))
            return s;
    return {};
}

QStringList MonitorController::activeSources() const
{
    QStringList out;
    for (const QString& s : m_order)
        if (isActive(s))
            out << s;
    return out;
}

QString MonitorController::statusBarText() const
{
    const int n = dongleCount();
    const QString dongles = n == 1 ? QStringLiteral("1 dongle") : QStringLiteral("%1 dongles").arg(n);
    if (n == 0)
        return QStringLiteral("No dongle");
    QStringList names;
    bool switching = false;
    for (const QString& s : m_order) {
        if (!isActive(s) && !isSelected(s))
            continue;
        names << m_entries.value(s).collector->name();
        switching |= m_arb->state(m_entries.value(s).collector->name()) == OwnerState::Switching;
    }
    const bool alt = alternating();
    if (switching && !alt)
        return QStringLiteral("Switching... (%1)").arg(dongles);
    if (names.isEmpty())
        return QStringLiteral("Stopped (%1)").arg(dongles);
    if (alt && m_dwellMs == 0)
        return QStringLiteral("Monitoring: %1, the others waiting (%2)").arg(names.join(QStringLiteral(" + ")), dongles);
    if (alt)
        return QStringLiteral("Monitoring: %1, alternating every %2 s (%3)")
            .arg(names.join(QStringLiteral(" + ")))
            .arg(alternateSeconds())
            .arg(dongles);
    return QStringLiteral("Monitoring: %1 (%2)").arg(names.join(QStringLiteral(" + ")), dongles);
}

bool MonitorController::isSelected(const QString& source) const { return m_entries.value(source).wanted; }

bool MonitorController::isWaiting(const QString& source) const { return isSelected(source) && !isActive(source); }

QStringList MonitorController::selectedSources() const
{
    QStringList out;
    for (const QString& s : m_order)
        if (isSelected(s))
            out << s;
    return out;
}

bool MonitorController::alternating() const
{
    QSet<QString> seen;
    for (const QString& s : m_order) {
        const Entry& e = m_entries[s];
        if (!e.wanted)
            continue;
        if (seen.contains(e.assigned))
            return true;
        seen.insert(e.assigned);
    }
    return false;
}

void MonitorController::setAlternateSeconds(int s)
{
    m_dwellMs = s > 0 ? std::clamp(s, 5, 600) * 1000 : 0;   // 0: no turns, the one on air keeps the dongle
    for (auto it = m_rotate.cbegin(); it != m_rotate.cend(); ++it)
        if (it.value()->isActive()) {
            if (m_dwellMs > 0)
                it.value()->start(m_dwellMs);
            else
                it.value()->stop();
        }
    refreshRotations();
    emit changed();
}

QString MonitorController::dongleSummary() const
{
    const int n = dongleCount();
    int unopenable = 0;
    for (const auto& d : m_devices)
        unopenable += d.openable ? 0 : 1;
    QString s;
    if (n == 0)
        s = QStringLiteral("No usable dongle");
    else if (n == 1) {
        for (const auto& d : m_devices)
            if (d.openable)
                s = QStringLiteral("1 dongle: %1").arg(d.displayName());
    } else {
        s = QStringLiteral("%1 dongles").arg(n);
    }
    if (unopenable > 0)
        s += QStringLiteral(" (%1 found but not usable - see Dongles below)").arg(unopenable);
    return s;
}

QString MonitorController::sourceOfOwner(const QString& owner) const
{
    for (const QString& s : m_order)
        if (m_entries.value(s).collector->name() == owner)
            return s;
    return {};
}

void MonitorController::onOwnerState(const QString& owner, OwnerState s, const QString& msg)
{
    const QString src = sourceOfOwner(owner);
    if (src.isEmpty())
        return;
    Entry& e = m_entries[src];
    if (s == OwnerState::Running) {
        e.retryDelayMs = 2000;
        e.lostDevice = false;
    } else if (s == OwnerState::Error) {
        const QString dev = m_arb->deviceOf(owner).isEmpty() ? e.assigned : m_arb->deviceOf(owner);
        if (msg == device::DeviceArbiter::stalledMessage()) {
            if (e.wanted)
                scheduleRetry(src);   // reset by the watchdog: comes back by itself
        } else if (!devicePresent(dev) || msg.contains(QLatin1String("disconnected"))) {
            e.lostDeviceId = dev;
            e.lostDevice = true;   // wait for the dongle to come back, then offer Resume
        } else if (e.wanted) {
            scheduleRetry(src);
        }
    }
    emit changed();
}

void MonitorController::scheduleRetry(const QString& source)
{
    if (!m_retry)
        return;
    Entry& e = m_entries[source];
    e.retryTimer->start(e.retryDelayMs);
    e.retryDelayMs = std::min(e.retryDelayMs * 2, 30000);   // back off
}

} // namespace sdrint
