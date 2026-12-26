// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "radio/radio_manager.h"

#include "collectors/monitor_controller.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QThread>
#include <algorithm>
#include <cmath>

namespace sdrint::radio {

namespace {
constexpr int kIdentifyPerPass = 12;
constexpr qint64 kChannelMs = 5000;    // and listened to this much longer, to see whether it is a control channel
constexpr qint64 kSureMs = 3000;       // recognised as the same thing this long: verified
constexpr int kPatience = 3;           // what looks promising is listened to this many times longer
constexpr int kMaxTries = 5;                  // in a row ...
constexpr qint64 kTryAgainMs = 5 * 60000;     // ... then only this often
qint64 nowMs() { return QDateTime::currentMSecsSinceEpoch(); }
QString mhz(double hz) { return QString::number(hz / 1e6, 'f', 4); }
} // namespace

QJsonObject SweepConfig::toJson() const
{
    QJsonArray r;
    for (const auto& p : ranges)
        r.append(QJsonArray{p.first, p.second});
    return {{QStringLiteral("ranges"), r}, {QStringLiteral("thresholdDb"), thresholdDb}, {QStringLiteral("dwellMs"), dwellMs},
            {QStringLiteral("continuous"), continuous}, {QStringLiteral("identify"), identify},
            {QStringLiteral("checkSec"), identifySec}, {QStringLiteral("lora"), lora}};
}

SweepConfig SweepConfig::fromJson(const QJsonObject& o)
{
    SweepConfig c;
    for (const QJsonValue& v : o.value(QStringLiteral("ranges")).toArray()) {
        const QJsonArray a = v.toArray();
        if (validFrequency(a.at(0).toDouble()) && validFrequency(a.at(1).toDouble()))
            c.ranges.append({a.at(0).toDouble(), a.at(1).toDouble()});
    }
    c.thresholdDb = std::clamp(o.value(QStringLiteral("thresholdDb")).toDouble(10), 4.0, 40.0);
    c.dwellMs = std::clamp(o.value(QStringLiteral("dwellMs")).toInt(60), 20, 2000);
    c.continuous = o.value(QStringLiteral("continuous")).toBool(true);
    c.identify = o.value(QStringLiteral("identify")).toBool(true);
    c.identifySec = std::clamp(o.value(QStringLiteral("checkSec")).toInt(15), 5, 120);
    c.lora = o.value(QStringLiteral("lora")).toBool(true);
    return c;
}

QJsonObject RadioManager::Config::toJson() const
{
    QJsonObject p;
    for (auto it = ppm.cbegin(); it != ppm.cend(); ++it)
        if (it.value())
            p[it.key()] = it.value();
    return {{QStringLiteral("deviceId"), deviceId}, {QStringLiteral("gainTenths"), gainTenths}, {QStringLiteral("ppm"), p},
            {QStringLiteral("squelchDb"), squelchDb}, {QStringLiteral("turnsSec"), turnsSec}};
}

RadioManager::Config RadioManager::Config::fromJson(const QJsonObject& o)
{
    Config c;
    c.deviceId = o.value(QStringLiteral("deviceId")).toString().left(128);
    c.gainTenths = std::clamp(o.value(QStringLiteral("gainTenths")).toInt(-1), -1, 500);
    const QJsonObject p = o.value(QStringLiteral("ppm")).toObject();
    for (auto it = p.begin(); it != p.end(); ++it)
        c.ppm[it.key()] = std::clamp(it.value().toInt(), -200, 200);
    c.squelchDb = std::clamp(o.value(QStringLiteral("squelchDb")).toDouble(6), 2.0, 40.0);
    c.turnsSec = std::clamp(o.value(QStringLiteral("turnsSec")).toInt(0), 0, 600);
    return c;
}

RadioManager::RadioManager(device::DeviceArbiter* arbiter, MonitorController* controller, dsp::SpectrumBus* bus, QObject* parent)
    : QObject(parent), m_arb(arbiter), m_ctl(controller), m_bus(bus), m_hits(new HitList(this))
{
    m_sweepCfg.ranges = {{450e6, 470e6}};
    m_replan.setSingleShot(true);
    m_replan.setInterval(0);
    connect(&m_replan, &QTimer::timeout, this, &RadioManager::replan);
    m_tick.setInterval(250);
    connect(&m_tick, &QTimer::timeout, this, &RadioManager::tick);
    m_tick.start();
    connect(&m_turn, &QTimer::timeout, this, [this] {
        ++m_turnOffset;
        replan();
    });
    connect(m_arb, &device::DeviceArbiter::stateChanged, this, &RadioManager::onOwnerState);
    connect(m_ctl, &MonitorController::changed, this, &RadioManager::replanSoon);
}

RadioManager::~RadioManager() { shutdown(); }

// ------------------------------------------------------------ storage

void RadioManager::load(const QString& dir)
{
    m_dir = dir;
    QFile f(QDir(dir).filePath(QStringLiteral("radio.json")));
    if (f.open(QIODevice::ReadOnly)) {
        const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
        m_cfg = Config::fromJson(o.value(QStringLiteral("config")).toObject());
        for (const QJsonValue& v : o.value(QStringLiteral("sweepDevices")).toArray())
            m_sweepDevices << v.toString();
        if (const QString one = o.value(QStringLiteral("sweepDevice")).toString(); !one.isEmpty())   // earlier versions
            m_sweepDevices = {one};
        const SweepConfig s = SweepConfig::fromJson(o.value(QStringLiteral("sweep")).toObject());
        if (!s.ranges.isEmpty())
            m_sweepCfg = s;
        const QJsonObject scan = o.value(QStringLiteral("scan")).toObject();
        m_scanCfg = ScanConfig::fromJson(scan.value(QStringLiteral("config")).toObject());
        m_scanDevice = scan.value(QStringLiteral("device")).toString();
        for (const QJsonValue& v : scan.value(QStringLiteral("list")).toArray())
            if (const ScanEntry e = ScanEntry::fromJson(v.toObject()); e.valid())
                m_scanlist.append(e);
        emit scanlistChanged();
    }
    m_hits->load(QDir(dir).filePath(QStringLiteral("hits.json")));
}

void RadioManager::save() const
{
    if (m_dir.isEmpty())
        return;
    QJsonArray list;
    for (const ScanEntry& e : m_scanlist)
        list.append(e.toJson());
    const QJsonObject scan{{QStringLiteral("config"), m_scanCfg.toJson()}, {QStringLiteral("device"), m_scanDevice}, {QStringLiteral("list"), list}};
    QSaveFile f(QDir(m_dir).filePath(QStringLiteral("radio.json")));
    if (f.open(QIODevice::WriteOnly)) {
        f.write(QJsonDocument(QJsonObject{{QStringLiteral("version"), 1}, {QStringLiteral("config"), m_cfg.toJson()},
                                          {QStringLiteral("sweep"), m_sweepCfg.toJson()}, {QStringLiteral("scan"), scan},
                                          {QStringLiteral("sweepDevices"), QJsonArray::fromStringList(m_sweepDevices)}}).toJson());
        f.commit();
    }
}

void RadioManager::shutdown()
{
    if (m_down)
        return;
    m_down = true;
    m_tick.stop();
    m_turn.stop();
    m_replan.stop();
    m_hits->save();
    save();
    for (const auto& rx : std::as_const(m_rx)) {
        rx->sink->disconnect(this);
        m_arb->stop(rx->owner);
    }
    for (const auto& s : std::as_const(m_sigs))
        if (s->dec)
            s->dec->stop();
    for (const auto& rx : std::as_const(m_rx))
        endSweepOn(*rx);
}

void RadioManager::setTurnSeconds(int s)
{
    s = s > 0 ? std::clamp(s, 5, 600) : 0;
    if (s == m_cfg.turnsSec)
        return;
    m_cfg.turnsSec = s;
    replanSoon();
    emit changed();
}

void RadioManager::setConfig(const Config& c)
{
    const bool restart = c.gainTenths != m_cfg.gainTenths || c.ppm != m_cfg.ppm;
    m_cfg = c;
    save();
    if (restart)
        for (const auto& rx : std::as_const(m_rx))
            rx->running = false;   // opened again with the new settings
    replanSoon();
    emit changed();
}

// ------------------------------------------------------------ signals

RadioManager::Sig* RadioManager::sig(quint64 id)
{
    auto it = m_sigs.find(id);
    return it == m_sigs.end() ? nullptr : it->get();
}

const RadioManager::Sig* RadioManager::sig(quint64 id) const
{
    auto it = m_sigs.find(id);
    return it == m_sigs.end() ? nullptr : it->get();
}

RadioManager::Rx* RadioManager::rxOf(quint64 id) const
{
    for (const auto& rx : m_rx)
        if (!rx->sweep && rx->ids.contains(id))
            return rx.get();
    return nullptr;
}

QList<RadioManager::Rx*> RadioManager::sweepers() const
{
    QList<Rx*> out;
    for (const auto& rx : m_rx)
        if (rx->sweep)
            out.append(rx.get());
    return out;
}

void RadioManager::hookDecoder(Sig* s)
{
    s->dec = new decode::Decoder(this);
    const quint64 id = s->id;
    if (s->parent)
        s->dec->setProfile(decode::Decoder::Profile::P25);
    connect(s->dec, &decode::Decoder::audio, this, [this, id](const QByteArray& pcm) {
        const Sig* s = sig(id);
        if (!s)
            return;
        const quint64 top = s->parent ? s->parent : id;
        emit signalAudio(top, pcm);
        if (heard(top))
            emit audio(pcm);
    });
    connect(s->dec, &decode::Decoder::position, this, &RadioManager::event);
    connect(s->dec, &decode::Decoder::heard, this, &RadioManager::event);
    connect(s->dec, &decode::Decoder::granted, this, [this, id](const decode::P25Grant& g) { onGrant(id, g); });
    s->dec->start();
}

quint64 RadioManager::open(double hz, Mode mode)
{
    if (!validFrequency(hz))
        return 0;
    for (const quint64 id : std::as_const(m_order))
        if (std::fabs(m_sigs[id]->freqHz - hz) < 1) {
            listen(id);
            return id;
        }
    auto s = std::make_shared<Sig>();
    s->id = m_next++;
    s->freqHz = std::round(hz);
    s->mode = mode;
    s->squelchDb = m_cfg.squelchDb;
    m_sigs.insert(s->id, s);
    m_order.append(s->id);
    hookDecoder(s.get());
    m_focus = s->id;
    m_yielded = false;
    m_sweepFirst = m_scanFirst = m_scanHeard = false;
    replanSoon();
    return s->id;
}

void RadioManager::close(quint64 id)
{
    Sig* s = sig(id);
    if (!s)
        return;
    m_talk.remove(id);
    m_origin.remove(id);
    if (Sig* c = sig(s->child)) {
        c->dec->stop();
        c->dec->deleteLater();
        m_sigs.remove(s->child);
    }
    s->dec->stop();
    s->dec->deleteLater();
    m_sigs.remove(id);
    m_order.removeAll(id);
    if (m_focus == id)
        m_focus = m_order.isEmpty() ? 0 : m_order.last();
    if (m_order.isEmpty())
        m_sweepFirst = !m_scanFirst;
    replanSoon();
}

void RadioManager::focus(quint64 id)
{
    if (m_order.contains(id))
        m_scanHeard = false;
    if (id == m_focus || !m_sigs.contains(id))
        return;
    m_focus = id;
    m_turnOffset = 0;
    replanSoon();
}

void RadioManager::listen(quint64 id)
{
    if (!m_sigs.contains(id))
        return;
    m_focus = id;
    m_yielded = false;
    m_yieldedDevices.remove(m_sigs[id]->device);
    m_sweepFirst = m_scanFirst = m_scanHeard = false;
    for (const auto& rx : std::as_const(m_rx))
        rx->retryAt = 0;
    replanSoon();
}

QString RadioManager::chosenDevice(quint64 id) const { const Sig* s = sig(id); return s ? s->device : QString(); }

void RadioManager::chooseDevice(quint64 id, const QString& dev)
{
    Sig* s = sig(id);
    if (!s || s->device == dev)
        return;
    s->device = dev;
    m_yieldedDevices.remove(dev);   // asked for: taken from whoever has it
    m_yielded = false;
    m_focus = id;
    if (!dev.isEmpty() && sweepDevices().contains(dev))
        m_sweepFirst = false;
    if (const Rx* rx = scanRx(); rx && rx->device == dev)
        m_scanFirst = false;
    replan();
}

void RadioManager::chooseSweepDevices(const QStringList& ids)
{
    if (ids == m_sweepDevices)
        return;
    m_sweepDevices = ids;
    for (const QString& d : ids)
        m_yieldedDevices.remove(d);
    if (m_sweepOn) {
        m_sweepFirst = true;
        m_scanFirst = false;
        m_yielded = false;
    }
    save();
    replan();
}

void RadioManager::chooseScanDevice(const QString& id)
{
    QStringList verify = chosenVerifyDevices();
    verify.removeAll(id);
    chooseSweepDevices(id.isEmpty() && verify.isEmpty() ? QStringList() : QStringList{id} + verify);
}

void RadioManager::chooseVerifyDevices(const QStringList& ids)
{
    const QString scan = chosenScanDevice();
    QStringList verify = ids;
    verify.removeAll(scan);
    chooseSweepDevices(scan.isEmpty() && verify.isEmpty() ? QStringList() : QStringList{scan} + verify);
}

QStringList RadioManager::sweepDevices() const
{
    QStringList out;
    for (const Rx* rx : sweepers())
        out << rx->device;
    return out;
}

QList<double> RadioManager::sweepChecks() const
{
    QList<double> out;
    for (const Rx* rx : sweepers())
        for (const auto& i : rx->sw.ident)
            if (const Hit* h = m_hits->find(i->hit))
                out << h->freqHz;
    return out;
}

QList<double> RadioManager::sweepQueue() const
{
    QList<double> out;
    for (const quint64 id : m_toIdentify)
        if (const Hit* h = m_hits->find(id))
            out << h->freqHz;
    return out;
}

void RadioManager::retune(quint64 id, double hz, Mode mode)
{
    Sig* s = sig(id);
    if (!s || !validFrequency(hz) || (s->freqHz == std::round(hz) && s->mode == mode))
        return;
    s->freqHz = std::round(hz);
    s->mode = mode;
    s->cls.reset();
    replanSoon();
}

void RadioManager::setSquelch(quint64 id, bool on, double db)
{
    if (Sig* s = sig(id)) {
        s->squelch = on;
        s->squelchDb = std::clamp(db, 2.0, 40.0);
        if (Rx* rx = rxOf(id))
            applyChannels(*rx);
    }
}

double RadioManager::frequency(quint64 id) const { const Sig* s = sig(id); return s ? s->freqHz : 0; }
Mode RadioManager::mode(quint64 id) const { const Sig* s = sig(id); return s ? s->mode : Mode::Nfm; }
decode::Decoder* RadioManager::decoder(quint64 id) const { const Sig* s = sig(id); return s ? s->dec : nullptr; }
Modulation RadioManager::modulation(quint64 id) const { const Sig* s = sig(id); return s ? s->cls.result() : Modulation(); }

bool RadioManager::squelch(quint64 id, double* db) const
{
    const Sig* s = sig(id);
    if (db)
        *db = s ? s->squelchDb : 6;
    return s && s->squelch;
}

QString RadioManager::spectrumSource(quint64 id) const
{
    const Rx* rx = rxOf(id);
    return rx ? rx->owner : QString();
}

RadioManager::Status RadioManager::status(quint64 id) const
{
    Status st;
    if (const Rx* rx = rxOf(id)) {
        st.device = rx->device;
        st.vfo = rx->sink->states().value(id);
        using device::OwnerState;
        if (rx->state == OwnerState::Error) {
            st.state = State::Error;
            st.text = rx->message;
        } else if (rx->state == OwnerState::Running) {
            st.state = State::Live;
            st.text = tr("Live");
        } else {
            st.state = State::Starting;
            st.text = tr("Starting…");
        }
        return st;
    }
    const Sig* s = sig(id);
    const Sig* child = s ? sig(s->child) : nullptr;
    if (child && child->active && rxOf(s->child)) {
        st.state = State::Waiting;
        st.device = rxOf(s->child)->device;
        st.text = tr("Following a call");
        st.vfo = rxOf(s->child)->sink->states().value(s->child);
    } else if (m_ctl->dongleCount() == 0) {
        st.state = State::NoDongle;
        st.text = tr("No usable dongle");
    } else if (const Rx* rx = scanRx(); rx && (sweepers().size() + 1 == m_rx.size() || (s && s->device == rx->device))) {
        st.state = State::Sweeping;
        st.text = tr("Paused while the scanlist is scanned");
    } else if (m_sweepOn && !sweepers().isEmpty() && (sweepers().size() == m_rx.size() || (s && sweepDevices().contains(s->device)))) {
        st.state = State::Sweeping;
        st.text = tr("Paused while sweeping");
    } else if ((m_rx.isEmpty() && m_yielded) || (s && m_yieldedDevices.contains(s->device))) {
        st.state = State::Yielded;
        st.text = tr("Paused: the dongle is used by another receiver");
    } else {
        st.state = State::Waiting;
        st.text = s && !s->device.isEmpty() ? tr("Waiting: its dongle is busy with another signal")
                  : m_cfg.turnsSec > 0 ? tr("Waiting for its turn") : tr("Waiting: too far from the signal in front for one dongle");
    }
    return st;
}

// ------------------------------------------------------------ dongles

void RadioManager::replanSoon()
{
    if (!m_down)
        m_replan.start();
}

QList<Vfo> RadioManager::vfosOf(const QList<quint64>& ids) const
{
    QList<Vfo> out;
    for (const quint64 id : ids) {
        const Sig* s = sig(id);
        if (!s)
            continue;
        Vfo v;
        v.id = id;
        v.freqHz = s->freqHz;
        v.mode = s->mode;
        v.squelch = s->squelch;
        v.squelchDb = s->squelchDb;
        v.audio = !s->parent;   // a followed call is digital: nothing to hear undecoded
        out.append(v);
    }
    return out;
}

bool RadioManager::fits(const QList<quint64>& ids, double* center) const
{
    QList<PlanChannel> ch;
    for (const quint64 id : ids)
        if (const Sig* s = sig(id))
            ch.append({s->freqHz, halfBandwidthHz(s->mode)});
    const QList<Batch> b = planBatches(ch);
    if (b.size() != 1)
        return false;
    *center = b[0].centerHz;
    return true;
}

bool RadioManager::collectorsOn(const QString& device) const
{
    for (const QString& s : m_ctl->sources())
        if (m_ctl->isSelected(s) && m_ctl->assignedDevice(s) == device)
            return true;
    return false;
}

void RadioManager::pauseReceiversOn(const QString& device, QStringList* paused)
{
    QStringList on;
    for (const QString& s : m_ctl->sources())
        if (m_ctl->isSelected(s) && m_ctl->assignedDevice(s) == device)
            on.append(s);
    // the ones waiting for their turn first: stopping the one on air hands the
    // dongle to the next selected receiver
    std::stable_sort(on.begin(), on.end(), [&](const QString& a, const QString& b) {
        return !m_ctl->isActive(a) && m_ctl->isActive(b);
    });
    for (const QString& s : std::as_const(on)) {
        paused->append(s);
        m_ctl->stop(s);
    }
}

std::shared_ptr<RadioManager::Rx> RadioManager::makeRx(const QString& device)
{
    auto rx = std::make_shared<Rx>();
    rx->device = device;
    rx->owner = QStringLiteral("Radio %1").arg(device);
    rx->sink = std::make_shared<WideReceiver>(rx->owner);
    rx->sink->setSpectrumBus(m_bus.data());
    connect(rx->sink.get(), &WideReceiver::audio, this, [this](quint64 id, const QByteArray& pcm) {
        const Sig* s = sig(id);
        if (!s || s->dec->muteAnalogue())   // the decoded voice instead of the modem noise
            return;
        const Sig* c = sig(s->child);
        emit signalAudio(id, pcm);
        if (heard(id) && !(c && c->active))
            emit audio(pcm);
    });
    connect(rx->sink.get(), &WideReceiver::tapped, this, [this](quint64 id, const decode::TapPtr& b) {
        if (Sig* s = sig(id)) {
            s->cls.feed(*b, s->dec->baud());
            s->dec->feed(b);
            if (!s->parent && s->squelch)   // without a squelch it is always "open"
                talkBlock(id, *b, s->dec, s->mode, id == m_scanSig ? QStringLiteral("Scanlist") : m_origin.value(id, QStringLiteral("its tab")));
            return;
        }
        for (const Rx* rx : sweepers())
            for (const auto& i : rx->sw.ident) {
                if (i->vfo != id)
                    continue;
            i->heard = i->heard || b->open;
            i->cls.feed(*b, i->dec ? i->dec->baud() : 0);
            if (i->dec)
                i->dec->feed(b);
            const Hit* h = m_hits->find(i->hit);
            talkBlock(id, *b, i->dec, h ? h->mode : Mode::Nfm, QStringLiteral("Sweep"));
        }
    });
    connect(rx->sink.get(), &WideReceiver::swept, this, [this, device](const SweepChunk& c) { onChunk(device, c); });
    connect(rx->sink.get(), &WideReceiver::loraFound, this,
            [this, device](quint64 serial, const LoraDetection& d) { onLora(device, serial, d); });
    return rx;
}

void RadioManager::releaseRx(const std::shared_ptr<Rx>& rx, bool giveBack)
{
    rx->sink->disconnect(this);
    endSweepOn(*rx);
    rx->scan = false;
    m_rx.removeAll(rx);
    m_arb->stop(rx->owner);
    if (giveBack)
        for (const QString& s : std::as_const(rx->paused))
            m_ctl->start(s);
}

void RadioManager::applyChannels(Rx& rx)
{
    if (!rx.sweep)
        rx.sink->setChannels(vfosOf(rx.ids), rx.center);
}

void RadioManager::replan()
{
    m_replan.stop();
    if (m_down)
        return;
    const QList<device::DongleInfo> devs = m_ctl->devices();
    auto usable = [&](const QString& id) {
        return std::any_of(devs.begin(), devs.end(), [&](const device::DongleInfo& d) { return d.id == id && d.openable; });
    };
    auto chosen = [&](quint64 id) {   // a dongle that is not there does not count
        const Sig* s = sig(id);
        const Sig* p = s ? sig(s->parent) : nullptr;
        const QString d = p ? p->followDevice : s ? s->device : QString();
        return usable(d) ? d : QString();
    };
    // the dongle that only receives this control channel's calls; empty: none
    auto callDongle = [&](const Sig* s) {
        return s && s->follow && usable(s->followDevice) && s->followDevice != chosen(s->id) ? s->followDevice : QString();
    };
    // ---- what is wanted, most important first
    QList<quint64> order;
    auto want = [&](quint64 id) {
        const Sig* s = sig(id);
        if (!s || order.contains(id))
            return;
        if (const Sig* c = sig(s->child); c && c->active && callDongle(s).isEmpty())
            order.append(s->child);   // the call first: its control channel can wait
        order.append(id);
    };
    want(m_focus);
    for (qsizetype i = 0; i < m_order.size(); ++i)
        want(m_order[(i + m_turnOffset) % m_order.size()]);
    struct Job {
        QList<quint64> ids;
        double center = 0;
        bool sweep = false;
        QString want;     // the dongle chosen for it; empty: any
        QString device;   // the one it gets
        bool scan = false;    // the scanlist
        bool spare = false;   // helps the sweep if a dongle is left over
        quint64 callsOf = 0;  // only for the calls of this control channel; no ids: between calls
    };
    QList<Job> jobs;
    QList<quint64> left = order;
    while (!left.isEmpty()) {
        Job j;
        j.ids = {left.takeFirst()};
        j.want = chosen(j.ids.first());
        fits(j.ids, &j.center);
        for (qsizetype i = 0; i < left.size();) {
            QList<quint64> more = j.ids;
            more.append(left[i]);
            double c = 0;
            const QString want = chosen(left[i]);
            if ((want.isEmpty() || j.want.isEmpty() || want == j.want) && fits(more, &c)) {
                if (j.want.isEmpty())
                    j.want = want;
                j.ids = more;
                j.center = c;
                left.removeAt(i);
            } else {
                ++i;
            }
        }
        jobs.append(j);
    }
    // taking turns: the groups move up one after the other
    const bool turns = m_cfg.turnsSec > 0 && jobs.size() > 1;
    if (turns && m_turnOffset)
        std::rotate(jobs.begin(), jobs.begin() + m_turnOffset % jobs.size(), jobs.end());
    // a dongle chosen for calls: next in line after the control channel
    for (qsizetype i = 0; i < jobs.size(); ++i) {
        const QList<quint64> ids = jobs[i].ids;
        for (const quint64 id : ids) {
            const Sig* s = sig(id);
            const QString dev = callDongle(s);
            if (dev.isEmpty())
                continue;
            const Sig* c = sig(s->child);
            Job j;
            j.callsOf = id;
            j.want = dev;
            if (c && c->active)
                j.ids = {c->id};
            fits({c ? c->id : id}, &j.center);   // between calls it stays where the last one was
            jobs.insert(++i, j);
        }
    }
    if (m_scanOn) {
        qsizetype at = m_scanFirst || jobs.isEmpty() ? 0 : 1;
        while (at > 0 && at < jobs.size() && jobs[at].callsOf)
            ++at;
        Job s;
        s.scan = true;
        s.want = usable(m_scanDevice) ? m_scanDevice : QString();
        jobs.insert(at, s);
    }
    bool sweepChosen = false;   // it runs on the dongles picked for it and no others
    if (m_sweepOn) {
        QStringList on;
        for (const QString& d : std::as_const(m_sweepDevices))
            if (usable(d) && !on.contains(d))
                on.append(d);
        sweepChosen = !on.isEmpty();
        if (sweepChosen && m_sweepDevices.first().isEmpty())
            on.prepend(QString());   // any dongle sweeps, but these verify
        if (on.isEmpty())
            on.append(QString());   // any
        qsizetype at = m_sweepFirst || jobs.isEmpty() ? 0 : 1;
        while (at > 0 && at < jobs.size() && jobs[at].callsOf)
            ++at;
        for (const QString& d : std::as_const(on)) {
            Job s;
            s.sweep = true;
            s.want = d;
            jobs.insert(at++, s);
        }
    }

    // ---- the dongles for it
    QStringList pool;
    for (const auto& rx : std::as_const(m_rx))   // the ones it has
        if (usable(rx->device) && !collectorsOn(rx->device))
            pool.append(rx->device);
    auto freeDongle = [&](const QString& id) {
        const QString owner = m_arb->ownerOfDevice(id);
        return !pool.contains(id) && usable(id) && !collectorsOn(id) && (owner.isEmpty() || owner.startsWith(QLatin1String("Radio ")));
    };
    if (freeDongle(m_cfg.deviceId))
        pool.prepend(m_cfg.deviceId);
    for (const device::DongleInfo& d : devs)
        if (freeDongle(d.id))
            pool.append(d.id);
    QHash<QString, QStringList> paused;
    // none is free: take one from a receiver, unless each job was given its own
    if (pool.isEmpty() && !m_yielded && std::any_of(jobs.begin(), jobs.end(), [](const Job& j) { return j.want.isEmpty(); })) {
        QString dev = usable(m_cfg.deviceId) ? m_cfg.deviceId : QString();
        for (const device::DongleInfo& d : devs)
            if (dev.isEmpty() && d.openable)
                dev = d.id;
        if (!dev.isEmpty()) {
            pauseReceiversOn(dev, &paused[dev]);
            pool.append(dev);
        }
    }
    // a signal that needs a dongle rather gets one that verifies than the one that scans
    if (pool.removeOne(m_scanner))
        pool.append(m_scanner);
    if (m_sweepOn && m_sweepCfg.identify && !sweepChosen)   // what is left over verifies
        for (qsizetype i = 0; i < pool.size(); ++i) {
            Job s;
            s.sweep = s.spare = true;
            jobs.append(s);
        }
    // each job in turn: the dongle chosen for it, the one it has, any other
    QStringList taken, reserved;
    for (const Job& j : std::as_const(jobs))
        if (!j.want.isEmpty())
            reserved.append(j.want);
    for (Job& j : jobs) {
        if (!j.want.isEmpty()) {
            if (taken.contains(j.want)) {
                // no other dongle was left for the control channel: they share this one, the call goes first
                if (!j.ids.isEmpty() && j.callsOf)
                    for (Job& o : jobs) {
                        if (o.device != j.want || !o.ids.contains(j.callsOf))
                            continue;
                        if (double c = 0; fits(o.ids + j.ids, &c)) {
                            o.ids += j.ids;
                            o.center = c;
                        } else {
                            o.ids = j.ids;
                            o.center = j.center;
                        }
                        break;
                    }
                continue;
            }
            if (!pool.contains(j.want)) {   // a receiver has it: it was asked for, so take it over
                if (m_yieldedDevices.contains(j.want))
                    continue;
                pauseReceiversOn(j.want, &paused[j.want]);
                pool.append(j.want);
            }
            j.device = j.want;
        } else {
            if (j.sweep && !j.spare && pool.contains(m_scanner) && !taken.contains(m_scanner) && !reserved.contains(m_scanner))
                j.device = m_scanner;
            for (const auto& rx : std::as_const(m_rx))
                if (j.device.isEmpty() && pool.contains(rx->device) && !taken.contains(rx->device) && !reserved.contains(rx->device)
                    && (j.sweep ? rx->sweep : j.scan ? rx->scan : !rx->sweep && !rx->scan && rx->ids.contains(j.ids.first())))
                    j.device = rx->device;
            for (const bool others : {false, true})   // rather not one that is wanted further down
                for (const QString& d : std::as_const(pool))
                    if (j.device.isEmpty() && !taken.contains(d) && (others || !reserved.contains(d)))
                        j.device = d;
        }
        if (!j.device.isEmpty())
            taken.append(j.device);
    }
    const bool short_ = std::any_of(jobs.begin(), jobs.end(), [](const Job& j) { return j.device.isEmpty() && !j.spare && !j.callsOf && !j.scan; });
    jobs.removeIf([](const Job& j) { return j.device.isEmpty(); });
    m_turn.setInterval(std::max(5, m_cfg.turnsSec) * 1000);
    if (turns && short_) {
        if (!m_turn.isActive())
            m_turn.start();
    } else {
        m_turn.stop();
    }

    const QStringList used = taken;
    for (const auto& rx : QList(m_rx))
        if (!used.contains(rx->device))
            releaseRx(rx, usable(rx->device) && !collectorsOn(rx->device));
    for (const auto& rx : std::as_const(m_rx))   // the sweep moves to another dongle
        if (rx->sweep && std::none_of(jobs.begin(), jobs.end(), [&](const Job& j) { return j.sweep && j.device == rx->device; })) {
            endSweepOn(*rx);
        }
    for (const auto& rx : std::as_const(m_rx))   // and the scan
        if (rx->scan && std::none_of(jobs.begin(), jobs.end(), [&](const Job& j) { return j.scan && j.device == rx->device; })) {
            rx->scan = false;
            rx->ids.clear();
        }
    const qint64 now = nowMs();
    for (const Job& job : std::as_const(jobs)) {
        const QString dev = job.device;
        std::shared_ptr<Rx> rx;
        for (const auto& r : std::as_const(m_rx))
            if (r->device == dev)
                rx = r;
        if (!rx) {
            rx = makeRx(dev);
            rx->paused = paused.value(dev);
            m_rx.append(rx);
        }
        if (job.sweep) {
            rx->sweep = true;
            rx->ids.clear();
            if (rx->center <= 0)
                rx->center = m_centers.value(0, 100e6);
        } else if (job.scan) {
            endSweepOn(*rx);
            if (!rx->scan) {
                rx->scan = true;
                scanOn(*rx);
            }
        } else {
            endSweepOn(*rx);
            rx->ids = job.ids;
            rx->center = job.center;
            applyChannels(*rx);
        }
        if (!rx->running && now >= rx->retryAt) {
            rx->cfg.sampleRate = uint32_t(kSampleRate);
            rx->cfg.centerHz = uint32_t(std::llround(rx->center));
            rx->cfg.gainTenthsDb = m_cfg.gainTenths;
            rx->cfg.ppm = m_cfg.ppm.value(dev, 0);
            rx->running = true;
            m_arb->start(rx->owner, dev, rx->cfg, rx->sink);
        }
    }
    assignSweep();
    emit changed();
}

void RadioManager::onOwnerState(const QString& owner, device::OwnerState s, const QString& msg)
{
    for (const auto& rx : QList(m_rx)) {
        if (rx->owner != owner)
            continue;
        rx->state = s;
        rx->message = msg;
        if (s == device::OwnerState::Stopped && msg.contains(QLatin1String("taken by"))) {
            m_yieldedDevices.insert(rx->device);
            m_yielded = true;   // a receiver was started on this dongle: it is theirs now
            rx->paused.clear();
            releaseRx(rx, false);
            replanSoon();
        } else if (s == device::OwnerState::Error || s == device::OwnerState::Stopped) {
            rx->running = false;
            rx->retryAt = nowMs() + 3000;
        }
        assignSweep();   // if it fails, another dongle takes over
        emit changed();
    }
}

QStringList RadioManager::pausedSources() const
{
    QStringList out;
    for (const auto& rx : m_rx)
        out += rx->paused;
    return out;
}

QStringList RadioManager::usedDevices() const
{
    QStringList out;
    for (const auto& rx : m_rx)
        out << rx->device;
    return out;
}

QString RadioManager::deviceUse(const QString& device) const
{
    for (const auto& rx : m_rx) {
        if (rx->device != device)
            continue;
        if (rx->sweep)
        {
            QStringList f;
            for (const auto& i : rx->sw.ident)
                if (const Hit* h = m_hits->find(i->hit))
                    f << mhz(h->freqHz);
            return !f.isEmpty() ? tr("verifying %1").arg(f.join(QStringLiteral(", "))) : rx->sw.scanning ? tr("sweeping") : tr("ready to verify");
        }
        QStringList f;
        for (const quint64 id : rx->ids)
            if (const Sig* s = sig(id))
                f << mhz(s->freqHz);
        if (rx->scan)
            return f.isEmpty() ? tr("scanning") : tr("scanning, on %1").arg(f.first());
        return f.isEmpty() ? tr("ready for calls") : f.join(QStringLiteral(", "));
    }
    return {};
}

// ------------------------------------------------------------ sweep

bool RadioManager::startSweep(const SweepConfig& c, QString* error)
{
    QList<double> centers;
    double total = 0;
    for (auto [lo, hi] : c.ranges) {
        if (hi < lo)
            std::swap(lo, hi);
        if (!validFrequency(lo) || !validFrequency(hi)) {
            if (error)
                *error = tr("The range must lie within 24 to 1766 MHz.");
            return false;
        }
        total += hi - lo;
        const int n = std::max(1, int(std::ceil((hi - lo) / WideReceiver::kStepHz)));
        const double mid = (lo + hi) / 2;
        for (int i = 0; i < n; ++i)   // whole steps, around the middle of the range
            centers.append(std::round(mid + (i - (n - 1) / 2.0) * WideReceiver::kStepHz));
    }
    if (centers.isEmpty() || m_ctl->dongleCount() == 0) {
        if (error)
            *error = centers.isEmpty() ? tr("Enter a frequency range.") : tr("No usable dongle is connected.");
        return false;
    }
    m_sweepCfg = c;
    if (c.learn)
        m_sweepCfg.continuous = m_sweepCfg.identify = false;
    m_centers = centers;
    m_passes = 0;
    m_toIdentify.clear();
    m_sweepOn = true;
    m_sweepFirst = true;
    m_scanFirst = false;
    m_yielded = false;
    for (const QString& d : std::as_const(m_sweepDevices))
        m_yieldedDevices.remove(d);
    for (Rx* rx : sweepers())
        dropIdent(*rx);
    m_toIdentify.clear();
    m_scanner.clear();   // from the start
    save();
    replanSoon();
    return true;
}

void RadioManager::stopSweep()
{
    if (!m_sweepOn)
        return;
    m_sweepOn = false;
    m_sweepFirst = false;
    for (Rx* rx : sweepers())
        endSweepOn(*rx);
    m_scanner.clear();
    m_toIdentify.clear();
    m_hits->save();
    replanSoon();
    emit changed();
}

void RadioManager::endSweepOn(Rx& rx)
{
    rx.sweep = false;
    for (decode::Decoder* d : std::as_const(rx.sw.decoders)) {
        d->stop();
        d->deleteLater();
    }
    dropIdent(rx);
    if (rx.device == m_scanner)
        m_scanner.clear();
    rx.sw = Sweeper();
}

// What it was verifying goes back to the queue.
void RadioManager::dropIdent(Rx& rx)
{
    for (const auto& i : std::as_const(rx.sw.ident)) {
        m_hits->hold(i->hit, false);
        m_toIdentify.insert(i->hit);
    }
    rx.sw.ident.clear();
}

// One dongle goes over the range; the others only verify.
void RadioManager::assignSweep()
{
    const QList<Rx*> all = sweepers();
    if (!m_sweepOn || all.isEmpty())
        return;
    auto works = [](const Rx* rx) { return rx->state != device::OwnerState::Error; };
    Rx* scanner = nullptr;
    for (Rx* rx : all)
        if (rx->device == m_scanner)
            scanner = rx;
    if (scanner && !works(scanner) && hasHelpers()) {
        scanner->sw.scanning = false;
        scanner = nullptr;
    }
    if (m_sweepDevices.size() && (!scanner || m_sweepDevices.first() != m_scanner))   // the one the user chose, if it is there
        for (Rx* rx : all)
            if (rx->device == m_sweepDevices.first() && works(rx))
                scanner = rx;
    if (const QStringList verify = chosenVerifyDevices(); !scanner || verify.contains(scanner->device))   // rather one that was not chosen to verify
        for (Rx* rx : all)
            if (works(rx) && !verify.contains(rx->device)) {
                scanner = rx;
                break;
            }
    for (const bool any : {false, true})
        for (Rx* rx : all)
            if (!scanner && (any || works(rx)))
                scanner = rx;
    const bool fresh = scanner->device != m_scanner;
    m_scanner = scanner->device;
    for (Rx* rx : all)
        if (rx != scanner && rx->sw.scanning) {   // no longer the one
            rx->sw.scanning = false;
            dropIdent(*rx);
            rx->sink->setChannels({}, rx->center);
        }
    if (fresh || (hasHelpers() && scanner->sw.scanning && !scanner->sw.ident.isEmpty()))   // the others do that now
        beginPass(*scanner);
}

// Are there dongles that only verify?
bool RadioManager::hasHelpers() const
{
    const QList<Rx*> all = sweepers();
    return m_sweepCfg.identify && std::any_of(all.begin(), all.end(), [this](const Rx* rx) {
        return rx->device != m_scanner && rx->state != device::OwnerState::Error;
    });
}

bool RadioManager::checking(quint64 hit) const
{
    for (const Rx* rx : sweepers())
        for (const auto& i : rx->sw.ident)
            if (i->hit == hit)
                return true;
    return false;
}

void RadioManager::beginPass(Rx& rx)
{
    Sweeper& w = rx.sw;
    dropIdent(rx);
    w.scanning = true;
    w.step = 0;
    w.identLeft = kIdentifyPerPass;
    SweepPlan p;
    p.centersHz = m_centers;
    p.dwellMs = m_sweepCfg.dwellMs;
    p.serial = w.serial = ++m_sweepSerial;
    rx.center = m_centers[0];
    rx.sink->setLoraScan(m_sweepCfg.lora && !m_sweepCfg.learn);
    rx.sink->setSweep(p);
}

double RadioManager::sweepProgress() const
{
    for (const Rx* rx : sweepers())
        if (rx->device == m_scanner && !m_centers.isEmpty())
            return std::min(1.0, double(rx->sw.step) / double(m_centers.size()));
    return 0;
}

QString RadioManager::verifyText() const
{
    QStringList f;
    for (const double hz : sweepChecks())
        f << mhz(hz);
    return f.isEmpty() ? QString() : tr("Verifying %1 MHz").arg(f.join(QStringLiteral(", ")));
}

QString RadioManager::sweepText() const
{
    if (!m_sweepOn)
        return {};
    const QList<Rx*> all = sweepers();
    if (all.isEmpty())
        return m_ctl->dongleCount() == 0 ? tr("No usable dongle") : tr("Sweep paused: the dongle is in use. Pick another one, or stop and start the sweep to take it.");
    QStringList parts, errors;
    for (const Rx* rx : all) {
        const Sweeper& w = rx->sw;
        if (rx->state == device::OwnerState::Error) {
            if (rx->device == m_scanner || m_sweepDevices.contains(rx->device))   // not asked for: it may as well not be there
                errors << rx->message;
        } else if (w.ident.isEmpty() && w.scanning) {
            parts << tr("Sweeping %1 MHz").arg(m_centers.value(std::min<qsizetype>(w.step, m_centers.size() - 1)) / 1e6, 0, 'f', 1);
        }
    }
    if (const QString v = verifyText(); !v.isEmpty())
        parts << v;
    if (!m_toIdentify.isEmpty())
        parts << tr("%1 in the queue").arg(m_toIdentify.size());
    parts << errors << tr("pass %1").arg(sweepPasses() + 1);
    return parts.join(QStringLiteral(" · "));
}

void RadioManager::onChunk(const QString& device, const SweepChunk& c)
{
    if (Rx* rx = scanRx(); rx && rx->device == device) {
        onScanChunk(*rx, c);
        return;
    }
    Rx* rx = nullptr;
    for (Rx* x : sweepers())
        if (x->device == device)
            rx = x;
    if (!m_sweepOn || !rx || !rx->sw.scanning || c.serial != rx->sw.serial || !rx->sw.ident.isEmpty())
        return;
    rx->sw.step = c.step + 1;
    const double first = c.centerHz - double(c.db.size() / 2) * c.binHz;
    std::vector<Peak> peaks = findPeaks(c.db.constData(), int(c.db.size()), first, c.binHz, m_sweepCfg.thresholdDb);
    // steps overlap a little, and reach past the ends of a range
    const double lo = c.centerHz - WideReceiver::kStepHz / 2, hi = c.centerHz + WideReceiver::kStepHz / 2;
    auto wanted = [&](double f) {
        if (f < lo || f >= hi)
            return false;
        for (const auto& r : m_sweepCfg.ranges)
            if (f >= std::min(r.first, r.second) - 1000 && f <= std::max(r.first, r.second) + 1000)
                return true;
        return false;
    };
    peaks.erase(std::remove_if(peaks.begin(), peaks.end(), [&](const Peak& p) {
                    // a faint sliver is a moment of something too weak to use, or a spur
                    return !wanted(p.freqHz) || (p.widthHz < 1500 && p.snrDb < m_sweepCfg.thresholdDb + 6);
                }), peaks.end());
    const QList<quint64> ids = m_hits->swept(lo, hi, peaks);
    for (const quint64 id : ids) {
        const Hit* h = m_hits->find(id);
        if (m_sweepCfg.learn && h && !h->manual) {
            m_hits->setIgnored(id, true);
            continue;
        }
        if (!m_sweepCfg.identify || !h || h->ignored || h->settled() || checking(id))
            continue;
        if (isDongleSpur(h->measuredHz, h->widthHz))
            m_hits->identified(id, QStringLiteral("Carrier"), QStringLiteral("Dongle spur"), Hit::Likely);
        else if (h->widthHz > 200000 && h->mode != Mode::Wfm)
            m_hits->identified(id, QStringLiteral("Wideband"), {}, Hit::None);
        else if (h->tries < kMaxTries || nowMs() - h->lastTryMs > kTryAgainMs)
            m_toIdentify.insert(id);
    }
    emit chunk(c);
    if (c.step + 1 < c.steps)
        return;
    ++m_passes;
    rx->sw.identLeft = kIdentifyPerPass;
    // with others to verify, it starts over at once
    if (!m_sweepCfg.identify || hasHelpers() || !beginIdentify(*rx))
        passDone(*rx);
    emit changed();
}

// The sweep's LoRa search found something: a chirp is LoRa and nothing
// else, so it is listed (verified) at once, and goes to Contacts.
void RadioManager::onLora(const QString& device, quint64 serial, const LoraDetection& d)
{
    Rx* rx = nullptr;
    for (Rx* x : sweepers())
        if (x->device == device)
            rx = x;
    if (!m_sweepOn || !rx || serial != rx->sw.serial || m_sweepCfg.learn)
        return;
    const bool wanted = std::any_of(m_sweepCfg.ranges.begin(), m_sweepCfg.ranges.end(), [&](const QPair<double, double>& r) {
        return d.freqHz >= std::min(r.first, r.second) - d.bandwidth / 2 && d.freqHz <= std::max(r.first, r.second) + d.bandwidth / 2;
    });
    if (!wanted || !inLoraBand(d.freqHz))
        return;
    Peak p;
    p.freqHz = d.freqHz;
    p.widthHz = d.bandwidth;
    p.snrDb = d.snrDb;
    // the sweep's own look at the spectrum counts it as seen; only what that
    // missed (below the noise, or between its looks) is added here
    quint64 id = 0;
    if (const Hit* known = m_hits->at(d.freqHz, d.bandwidth / 2); known && known->service.isEmpty()) {
        id = known->id;
    } else {
        const QList<quint64> ids = m_hits->swept(d.freqHz - 1, d.freqHz + 1, {p});
        if (ids.isEmpty())
            return;
        id = ids.first();
    }
    const Hit* h = m_hits->find(id);
    if (!h || h->ignored)
        return;
    const QString modulation = loraModulation(d.sf, d.bandwidth);
    const QString protocol = d.plan.isEmpty() ? QStringLiteral("LoRa") : QStringLiteral("Likely %1").arg(d.plan);
    m_hits->identified(id, modulation, protocol, Hit::Confirmed);
    if (!d.plan.isEmpty())
        m_hits->place(id, d.freqHz, d.bandwidth);   // the channel plan's frequency
    m_toIdentify.remove(id);   // nothing to listen for: it is known what it is

    // to Contacts, at most once a minute for each; one transmitter is one
    // contact, under the frequency of its entry in the list
    const double hz = m_hits->find(id) ? m_hits->find(id)->freqHz : d.freqHz;
    Event e;
    e.tsMs = nowMs();
    e.source = kSourceRadio;
    e.freqMhz = hz / 1e6;
    e.sourceId = QStringLiteral("LoRa %1 SF%2/%3").arg(hz / 1e6, 0, 'f', 4).arg(d.sf).arg(d.bandwidth / 1e3);
    if (e.tsMs - m_loraLogged.value(e.sourceId) < 60000)
        return;
    m_loraLogged.insert(e.sourceId, e.tsMs);
    e.name = d.plan.isEmpty() ? QStringLiteral("LoRa %1 MHz").arg(hz / 1e6, 0, 'f', 4)
                              : QStringLiteral("%1 %2 MHz").arg(d.plan).arg(hz / 1e6, 0, 'f', 4);
    e.summary = QStringLiteral("%1%2, SNR %3 dB").arg(modulation, d.plan.isEmpty() ? QString() : QStringLiteral(", likely ") + d.plan)
                    .arg(d.snrDb, 0, 'f', 0);
    e.payload = {{QStringLiteral("protocol"), QStringLiteral("LoRa")}, {QStringLiteral("kind"), QStringLiteral("lora")},
                 {QStringLiteral("sf"), d.sf}, {QStringLiteral("bandwidth_khz"), d.bandwidth / 1e3},
                 {QStringLiteral("plan"), d.plan}, {QStringLiteral("snr_db"), std::round(d.snrDb)},
                 {QStringLiteral("text"), e.summary}};
    emit event(e);
}

// A dongle has nothing left to do for now.
void RadioManager::passDone(Rx& rx)
{
    if (m_sweepCfg.continuous) {
        if (rx.device == m_scanner) {
            beginPass(rx);
            return;
        }
    } else {
        rx.sw.scanning = false;
        const QList<Rx*> all = sweepers();
        if (m_toIdentify.isEmpty() && std::none_of(all.begin(), all.end(), [](const Rx* r) { return r->sw.scanning || !r->sw.ident.isEmpty(); })) {
            stopSweep();
            return;
        }
    }
    rx.sink->setChannels({}, rx.center);   // waits for the next one
}

// Listens to the unknown signals in the queue, as many at once as fit: the ones on the air first.
bool RadioManager::beginIdentify(Rx& rx)
{
    Sweeper& w = rx.sw;
    w.ident.clear();
    if (w.identLeft <= 0)
        return false;
    m_toIdentify.removeIf([this](quint64 id) {   // or has it been dealt with meanwhile?
        const Hit* h = m_hits->find(id);
        return !h || h->ignored || h->settled();
    });
    QList<quint64> ids = m_toIdentify.values();
    const qint64 now = nowMs();
    std::sort(ids.begin(), ids.end(), [this, now](quint64 a, quint64 b) {
        const Hit *x = m_hits->find(a), *y = m_hits->find(b);
        const bool xNow = now - x->lastMs < 5000, yNow = now - y->lastMs < 5000;
        if (xNow != yNow)
            return xNow;
        if ((x->seen > 1) != (y->seen > 1))   // seen once may have been a blip
            return x->seen > 1;
        if (x->confidence != y->confidence)   // the unknown ones before the guesses
            return x->confidence < y->confidence;
        return x->tries != y->tries ? x->tries < y->tries : x->snrDb > y->snrDb;
    });
    const int atOnce = std::clamp(QThread::idealThreadCount() / 4, 1, 3);
    QList<PlanChannel> plan;
    QList<Vfo> vfos;
    double center = 0;
    for (const quint64 id : std::as_const(ids)) {
        if (w.ident.size() >= atOnce)
            break;
        const Hit* h = m_hits->find(id);
        QList<PlanChannel> more = plan;
        more.append({h->freqHz, halfBandwidthHz(h->mode)});
        const QList<Batch> b = planBatches(more);
        if (b.size() != 1)
            continue;
        plan = more;
        center = b[0].centerHz;
        auto i = std::make_shared<Ident>();
        i->vfo = m_next++;
        i->hit = id;
        while (w.decoders.size() <= w.ident.size()) {
            auto* d = new decode::Decoder(this);
            // what the sweep hears is a contact only with something to it:
            // a position, weather, a message, a sensor, somebody talking
            auto useful = [this](Event e) {
                const QString k = e.payload.value(QStringLiteral("kind")).toString();
                if (!e.hasPosition() && k != QLatin1String("weather") && k != QLatin1String("voice") && k != QLatin1String("text")
                    && k != QLatin1String("sensor") && k != QLatin1String("gps"))
                    return;
                e.payload[QStringLiteral("via")] = QStringLiteral("Sweep");
                emit event(e);
            };
            connect(d, &decode::Decoder::position, this, useful);
            connect(d, &decode::Decoder::heard, this, useful);
            d->start();
            w.decoders.append(d);
        }
        i->dec = w.decoders[w.ident.size()];
        w.ident.append(i);
        Vfo v;
        v.id = i->vfo;
        v.freqHz = h->freqHz;
        v.mode = h->mode;
        v.squelchDb = std::min(6.0, m_sweepCfg.thresholdDb);
        v.audio = false;
        vfos.append(v);
        m_toIdentify.remove(id);
        m_hits->hold(id, true);
        --w.identLeft;
    }
    if (w.ident.isEmpty())
        return false;
    rx.center = center;
    rx.sink->setChannels(vfos, center);
    w.identSince = nowMs();
    emit changed();
    return true;
}

void RadioManager::identifyTick(Rx& rx)
{
    Sweeper& w = rx.sw;
    const qint64 now = nowMs();
    if (w.ident.isEmpty()) {
        if (!w.scanning && m_sweepOn && rx.state == device::OwnerState::Running) {   // one that only verifies
            w.identLeft = kIdentifyPerPass;
            if (!m_toIdentify.isEmpty() && !beginIdentify(rx))
                passDone(rx);
        }
        return;
    }
    bool all = true, promising = false, heard = false;
    for (const auto& i : std::as_const(w.ident)) {
        const Hit* h = m_hits->find(i->hit);
        const bool here = h && std::fabs(i->dec->frequency() - h->freqHz) < 1;
        // verified, and as the same thing all along
        const QString proto = here && i->dec->verified() ? i->dec->protocol() : QString();
        if (proto != i->proto) {
            i->proto = proto;
            i->since = proto.isEmpty() ? 0 : now;
        }
        const bool sure = i->since && now - i->since >= kSureMs;
        // whether it is a control channel takes a little longer to tell
        const bool done = sure && (now - i->since >= kSureMs + kChannelMs || !channelOpen(i->dec));
        all = all && done;
        heard = heard || i->heard;
        promising = promising || (!done && here && (i->dec->digital() || (i->heard && i->cls.result().digital)));
    }
    const qint64 spent = now - w.identSince, enough = m_sweepCfg.identifySec * 1000;
    // nothing on the air at all: it will be there another time
    if (all || (!heard && spent > 3000) || spent >= enough * kPatience || (spent >= enough && !promising))
        endIdentify(rx);
}

void RadioManager::endIdentify(Rx& rx)
{
    const qint64 now = nowMs();
    const QList<std::shared_ptr<Ident>> done = rx.sw.ident;
    rx.sw.ident.clear();
    for (const auto& i : done) {
        m_hits->hold(i->hit, false);
        const Hit* h = m_hits->find(i->hit);
        if (!h)
            continue;
        const bool sure = i->since && now - i->since >= kSureMs;
        if (i->heard && std::fabs(i->dec->frequency() - h->freqHz) < 1 && (sure || !i->dec->digital()))
            learnFrom(i->hit, i->dec, i->cls.result());
        if (sure)
            m_hits->setChannel(i->hit, i->dec->channelUse(), true);
        h = m_hits->find(i->hit);
        if (h && !h->settled())   // it gets more chances: signals fade
            m_hits->tried(i->hit);
    }
    if (rx.device != m_scanner)
        rx.sw.identLeft = kIdentifyPerPass;
    if (!beginIdentify(rx))
        passDone(rx);
    emit changed();
}

bool RadioManager::channelOpen(const decode::Decoder* d) const
{
    return decode::isTrunkable(d->protocol()) && d->channelUse() == decode::ChannelUse::Unknown;
}

void RadioManager::learnFrom(quint64 hit, const decode::Decoder* d, const Modulation& m)
{
    if (d->digital() && !d->verified())
        return;   // not certain yet
    if (d->digital()) {
        const QString p = d->protocol();
        static const QHash<QString, QString> mods{
            {QStringLiteral("P25 Phase 1"), QStringLiteral("C4FM")},   {QStringLiteral("P25 Phase 2"), QStringLiteral("H-DQPSK")},
            {QStringLiteral("DMR"), QStringLiteral("4FSK")},           {QStringLiteral("NXDN48"), QStringLiteral("4FSK")},
            {QStringLiteral("NXDN96"), QStringLiteral("4FSK")},        {QStringLiteral("D-STAR"), QStringLiteral("GMSK")},
            {QStringLiteral("Yaesu System Fusion"), QStringLiteral("C4FM")}, {QStringLiteral("M17"), QStringLiteral("4FSK")},
            {QStringLiteral("dPMR"), QStringLiteral("4FSK")},          {QStringLiteral("AIS"), QStringLiteral("GMSK")},
            {QStringLiteral("APRS"), QStringLiteral("AFSK 1200")},     {QStringLiteral("ACARS"), QStringLiteral("AM-MSK")},
            {QStringLiteral("FLEX"), QStringLiteral("FSK")},           {QStringLiteral("RDS"), QStringLiteral("WFM")}};
        const QString mod = p.startsWith(QLatin1String("POCSAG")) ? QStringLiteral("FSK") : mods.value(p, m.name);
        m_hits->identified(hit, mod, p == QLatin1String("RDS") ? QStringLiteral("FM broadcast") : p, Hit::Confirmed);
        m_hits->setChannel(hit, d->channelUse(), false);
    } else if (!m.digital && (d->protocol() == QLatin1String("CTCSS") || d->protocol() == QLatin1String("DCS"))) {
        // a squelch code: two-way radio for certain
        m_hits->identified(hit, QStringLiteral("FM"), QStringLiteral("Analog voice (%1)").arg(d->protocol()), Hit::Confirmed);
    } else if (const Hit* h = m_hits->find(hit); h && h->widthHz > 0 && h->widthHz < 1500 && !m.digital) {
        m_hits->identified(hit, QStringLiteral("Carrier"), QStringLiteral("Unmodulated"), Hit::Likely);
    } else if (!m.name.isEmpty()) {
        const QString p = m.digital ? QStringLiteral("Unknown digital")
                          : m.name == QLatin1String("FM")  ? QStringLiteral("Analog voice")
                          : m.name == QLatin1String("AM")  ? QStringLiteral("AM voice")
                          : m.name == QLatin1String("WFM") ? QStringLiteral("FM broadcast")
                                                           : QStringLiteral("Unmodulated");
        m_hits->identified(hit, m.name, p, Hit::Likely);
    }
}

// ------------------------------------------------------------ scanlist

RadioManager::Rx* RadioManager::scanRx() const
{
    for (const auto& rx : m_rx)
        if (rx->scan)
            return rx.get();
    return nullptr;
}

void RadioManager::planScanlist()
{
    m_scanCh = scanChannels(m_scanlist, m_scanSkip);
    m_scanSteps = planScan(m_scanCh);
    m_scanLevel = QVector<float>(m_scanCh.size(), -99.f);
    m_scanStepNow = -1;
}

void RadioManager::setScanlist(const QList<ScanEntry>& list)
{
    m_scanlist = list;
    save();
    emit scanlistChanged();
    if (!m_scanOn)
        return;
    planScanlist();
    if (m_scanCh.isEmpty()) {
        stopScan();
        return;
    }
    Rx* rx = scanRx();
    const Sig* s = sig(m_scanSig);
    // it stays where it is if that is still on the list
    if (rx && !(scanStopped() && std::any_of(m_scanCh.cbegin(), m_scanCh.cend(), [&](const ScanChannel& c) { return c.freqHz == s->freqHz && c.mode == s->mode; })))
        scanOn(*rx);
    emit changed();
}

void RadioManager::setScanConfig(const ScanConfig& c)
{
    m_scanCfg = c;
    save();
    if (Sig* s = sig(m_scanSig))
        s->squelchDb = c.squelchDb;
    if (Rx* rx = scanRx(); rx && !rx->ids.isEmpty())
        applyChannels(*rx);
}

bool RadioManager::startScan(QString* error)
{
    m_scanSkip.clear();
    planScanlist();
    QString why;
    if (m_scanCh.isEmpty())
        why = m_scanlist.isEmpty() ? tr("The scanlist is empty: add a frequency, a range or one of the lists.") : tr("Nothing on the scanlist is ticked.");
    else if (m_scanCh.size() > kMaxScanChannels)
        why = tr("These are %1 channels; %2 at most can be scanned. Untick a range or give it a wider step.").arg(m_scanCh.size()).arg(kMaxScanChannels);
    else if (m_ctl->dongleCount() == 0)
        why = tr("No usable dongle is connected.");
    if (!why.isEmpty()) {
        if (error)
            *error = why;
        return false;
    }
    if (!m_scanSig) {
        auto s = std::make_shared<Sig>();
        s->id = m_scanSig = m_next++;
        s->freqHz = m_scanCh.first().freqHz;
        s->squelchDb = m_scanCfg.squelchDb;
        m_sigs.insert(s->id, s);
        hookDecoder(s.get());
    }
    m_scanOn = m_scanFirst = m_scanHeard = true;
    m_scanHold = false;
    m_sweepFirst = false;
    m_yielded = false;
    m_yieldedDevices.remove(m_scanDevice);
    if (Rx* rx = scanRx())
        scanOn(*rx);
    replanSoon();
    emit changed();
    return true;
}

void RadioManager::stopScan()
{
    if (!m_scanOn)
        return;
    m_scanOn = m_scanFirst = m_scanHold = m_scanHeard = false;
    if (Rx* rx = scanRx()) {   // the next plan gives the dongle to others, or back
        rx->ids.clear();
        rx->sink->setChannels({}, rx->center);
    }
    if (Sig* s = sig(m_scanSig)) {
        s->dec->stop();
        s->dec->deleteLater();
        m_sigs.remove(m_scanSig);
    }
    m_scanSig = 0;
    save();
    replanSoon();
    emit changed();
}

void RadioManager::chooseScanlistDevice(const QString& id)
{
    if (id == m_scanDevice)
        return;
    m_scanDevice = id;
    m_yieldedDevices.remove(id);
    if (m_scanOn) {
        m_scanFirst = true;
        m_sweepFirst = false;
        m_yielded = false;
    }
    save();
    replan();
}

void RadioManager::hearScan()
{
    m_scanHeard = m_scanOn;
}

bool RadioManager::heard(quint64 id) const
{
    if (!m_scanOn || !scanRx())
        return id == m_focus;
    const Sig* f = sig(m_focus);
    const bool scan = m_scanHeard || !f || !(rxOf(m_focus) || rxOf(f->child));   // or the signal in front is silent anyway
    return id == (scan ? m_scanSig : m_focus);
}

double RadioManager::heardFrequency() const
{
    return heard(m_scanSig) && m_scanSig ? (scanStopped() ? frequency(m_scanSig) : 0) : frequency(m_focus);
}

void RadioManager::scanOn(Rx& rx)
{
    if (m_scanSteps.isEmpty())
        return;
    m_scanHold = false;
    rx.ids.clear();
    SweepPlan p;
    for (const ScanStep& s : std::as_const(m_scanSteps))
        p.centersHz.append(s.centerHz);
    p.dwellMs = 60;
    p.serial = m_scanSerial = ++m_sweepSerial;
    rx.center = p.centersHz.first();
    rx.sink->setLoraScan(false);   // the Scanlist only listens for its channels
    rx.sink->setSweep(p);
    emit changed();
}

void RadioManager::onScanChunk(Rx& rx, const SweepChunk& c)
{
    if (!m_scanOn || c.serial != m_scanSerial || !rx.ids.isEmpty() || c.step >= m_scanSteps.size())
        return;
    if (m_scanLevel.size() != m_scanCh.size())
        m_scanLevel = QVector<float>(m_scanCh.size(), -99.f);
    m_scanStepNow = c.step;
    const int i = busyChannel(c.db, c.binHz, c.centerHz, m_scanCh, m_scanSteps[c.step].channels, m_scanCfg.squelchDb, &m_scanLevel);
    if (i >= 0)
        scanStop(rx, m_scanCh[i]);
}

void RadioManager::scanStop(Rx& rx, const ScanChannel& c)
{
    Sig* s = sig(m_scanSig);
    if (!s)
        return;
    s->freqHz = c.freqHz;
    s->mode = c.mode;
    s->squelchDb = m_scanCfg.squelchDb;
    s->cls.reset();
    rx.ids = {s->id};
    fits(rx.ids, &rx.center);
    applyChannels(rx);
    m_scanSince = nowMs();
    m_scanTalk = 0;
    emit changed();
}

void RadioManager::scanTick()
{
    Rx* rx = scanRx();
    const Sig* s = sig(m_scanSig);
    if (!rx || !s || rx->ids.isEmpty() || rx->state != device::OwnerState::Running)
        return;
    const qint64 now = nowMs();
    const VfoState st = rx->sink->states().value(s->id);
    if (st.lastOpenMs >= m_scanSince) {
        const bool first = !m_scanTalk;
        m_scanTalk = st.open ? now : st.lastOpenMs;
        for (ScanEntry& e : m_scanlist)
            if (e.on && e.covers(s->freqHz)) {
                e.lastMs = m_scanTalk;
                e.lastHz = s->freqHz;
                e.heard += first;
            }
        emit scanlistChanged();
    }
    // what was only a crackle is left at once
    const bool over = m_scanTalk ? now - m_scanTalk > m_scanCfg.resumeSec * 1000 : now - m_scanSince > 700;
    if (over && !st.open && !m_scanHold)
        scanOn(*rx);
}

void RadioManager::skipScan()
{
    Rx* rx = scanRx();
    if (!rx || rx->ids.isEmpty())
        return;
    m_scanSkip.insert(std::llround(frequency(m_scanSig)));
    planScanlist();
    if (m_scanCh.isEmpty())   // that was the last one
        stopScan();
    else
        scanOn(*rx);
}

void RadioManager::holdScan(bool on)
{
    m_scanHold = on && scanStopped();
    emit changed();
}

RadioManager::ScanView RadioManager::scanView() const
{
    ScanView v;
    v.channels = m_scanCh;
    v.levelDb = m_scanLevel;
    v.squelchDb = m_scanCfg.squelchDb;
    if (m_scanOn && !scanStopped() && m_scanStepNow >= 0 && m_scanStepNow < m_scanSteps.size() && scanRx())
        v.stepNow = m_scanSteps[m_scanStepNow].channels;
    return v;
}

RadioManager::ScanStatus RadioManager::scanStatus() const
{
    ScanStatus st;
    st.on = m_scanOn;
    st.channels = int(m_scanCh.size());
    if (!m_scanOn)
        return st;
    const Rx* rx = scanRx();
    if (!rx) {
        st.text = m_ctl->dongleCount() == 0 ? tr("No usable dongle")
                                            : tr("Paused: the dongle is in use. Pick another one, or stop and start the scan to take it.");
        return st;
    }
    st.device = rx->device;
    if (rx->state == device::OwnerState::Error) {
        st.text = rx->message;
        return st;
    }
    if (rx->state != device::OwnerState::Running) {
        st.text = tr("Starting…");
        return st;
    }
    st.running = true;
    const Sig* s = sig(m_scanSig);
    if (rx->ids.isEmpty() || !s) {
        st.text = tr("Scanning %n channel(s)", nullptr, st.channels);
        return st;
    }
    const VfoState v = rx->sink->states().value(s->id);
    st.freqHz = s->freqHz;
    st.mode = s->mode;
    st.open = v.open;
    st.snrDb = v.snrDb;
    if (s->dec && std::fabs(s->dec->frequency() - s->freqHz) < 1)
        st.protocol = s->dec->protocol();
    st.text = m_scanHold ? tr("Held") : v.open ? tr("Listening") : tr("Waiting for a reply");
    return st;
}

// ------------------------------------------------------------ following calls

void RadioManager::setFollow(quint64 id, bool on)
{
    Sig* s = sig(id);
    if (!s || s->follow == on)
        return;
    s->follow = on;
    s->waiting.clear();
    if (Sig* c = on ? nullptr : sig(s->child))
        endFollow(*c, QStringLiteral("following was switched off"));
    if (on)
        m_yieldedDevices.remove(s->followDevice);
    replanSoon();   // the dongle for the calls is opened, or given back
    emit changed();
}

QString RadioManager::chosenFollowDevice(quint64 id) const { const Sig* s = sig(id); return s ? s->followDevice : QString(); }

void RadioManager::chooseFollowDevice(quint64 id, const QString& dev)
{
    Sig* s = sig(id);
    if (!s || s->followDevice == dev)
        return;
    s->followDevice = dev;
    m_yieldedDevices.remove(dev);   // asked for: taken from whoever has it
    if (!dev.isEmpty() && sweepDevices().contains(dev))
        m_sweepFirst = false;
    if (const Rx* rx = scanRx(); rx && rx->device == dev)
        m_scanFirst = false;
    replan();
}

RadioManager::FollowInfo RadioManager::follow(quint64 id) const
{
    FollowInfo f;
    if (const Sig* s = sig(id)) {
        f.on = s->follow;
        f.calls = s->calls;
        const Rx* own = rxOf(id);
        f.shared = own && !s->followDevice.isEmpty() && own->device == s->followDevice;
        if (const Sig* c = sig(s->child)) {
            f.active = c->active;
            f.call = c->call;
            f.quality = c->quality;
            if (c->dec)
                f.protocol = c->dec->protocol();
            if (const Rx* rx = c->active ? rxOf(c->id) : nullptr) {
                f.received = true;
                f.device = rx->device;
            }
        }
    }
    return f;
}

namespace {
// A call the control channel has not repeated for this long is over.
constexpr qint64 kWaitingMs = 3000;
// After a call, the next one of the same conversation is waited for this
// long: the others wait meanwhile, so a reply is not missed.
constexpr qint64 kReplyMs = 1500;

// The reply to a call: the same talkgroup, or the other radio of a call
// between two.
bool sameConversation(const decode::P25Grant& a, const decode::P25Grant& b)
{
    if (a.unit != b.unit)
        return false;
    if (!a.unit)
        return a.target == b.target;
    return a.target == b.target || (a.source && a.source == b.target) || (b.source && b.source == a.target);
}
} // namespace

void RadioManager::onGrant(quint64 id, const decode::P25Grant& g)
{
    Sig* s = sig(id);
    if (!s || s->parent || !s->follow)
        return;
    const qint64 now = nowMs();
    Sig* c = sig(s->child);
    if (c && c->active && c->call.sameCall(g)) {
        c->call.merge(g);
        return;
    }
    if (!wanted(*s, g, now)) {
        followNote(*s, g, g.encrypted ? QStringLiteral("not followed: encrypted")
                          : s->skip.value(g.target, 0) > now ? QStringLiteral("not followed: this talkgroup was encrypted a moment ago, skipped for 5 minutes")
                          : !rxOf(s->id) ? QStringLiteral("not followed: the control channel has no dongle now")
                                         : QStringLiteral("not followed: the frequency cannot be tuned"));
        return;
    }
    if (c && c->active)
        followNote(*s, g, QStringLiteral("waiting: another call is followed (%1)").arg(c->call.text()));
    // one call at a time: the others are remembered, for when it is over
    auto it = std::find_if(s->waiting.begin(), s->waiting.end(), [&](const Sig::Waiting& w) { return w.call.sameCall(g); });
    Sig::Waiting w{g, now};
    if (it != s->waiting.end()) {
        w.call = it->call;
        w.call.merge(g);
        s->waiting.erase(it);
    }
    s->waiting.prepend(w);
    nextCall(*s, now);
}

bool RadioManager::wanted(const Sig& s, const decode::P25Grant& g, qint64 now) const
{
    return !g.encrypted && s.skip.value(g.target, 0) <= now && rxOf(s.id) && validFrequency(double(g.freqHz));
}

// When no call is followed: the waiting one of the same conversation, or
// after a moment the one the control channel said last.
void RadioManager::nextCall(Sig& s, qint64 now)
{
    const Sig* c = sig(s.child);
    if (!s.follow || (c && c->active))
        return;
    s.waiting.removeIf([&](const Sig::Waiting& w) { return now - w.seen > kWaitingMs || !wanted(s, w.call, now); });
    if (s.waiting.isEmpty())
        return;
    qsizetype pick = -1;
    if (c && c->call.freqHz > 0)
        for (qsizetype i = 0; i < s.waiting.size() && pick < 0; ++i)
            if (sameConversation(s.waiting[i].call, c->call))
                pick = i;
    if (pick < 0) {
        if (c && now - s.endedAt < kReplyMs) {
            followNote(s, s.waiting.first().call, QStringLiteral("waiting: a reply to %1 may still come").arg(c->call.text()));
            return;
        }
        pick = 0;
    }
    const decode::P25Grant g = s.waiting.takeAt(pick).call;
    startCall(s, g, now);
}

void RadioManager::startCall(Sig& parent, const decode::P25Grant& g, qint64 now)
{
    Sig* s = &parent;
    Sig* c = sig(s->child);
    if (!c) {
        auto n = std::make_shared<Sig>();
        n->id = m_next++;
        n->parent = s->id;
        m_sigs.insert(n->id, n);
        s->child = n->id;
        c = n.get();
        hookDecoder(c);
    }
    c->freqHz = double(g.freqHz);
    c->mode = Mode::Nfm;
    c->call = g;
    c->callSince = now;
    c->firstTalk = 0;
    c->quality = -1;
    c->active = true;
    ++s->calls;
    c->dec->setP25System(s->dec->p25System());
    c->dec->setSlot(c->freqHz, g.slot);
    s->dec->note(QStringLiteral("following %1 · %2 MHz").arg(g.text()).arg(c->freqHz / 1e6, 0, 'f', 4));
    replan();
}

// A grant is repeated many times: each thing about it is noted once in a while.
void RadioManager::followNote(Sig& s, const decode::P25Grant& g, const QString& what)
{
    const qint64 now = nowMs();
    const QString key = QStringLiteral("%1/%2/%3/%4/").arg(g.freqHz).arg(g.slot).arg(g.target).arg(g.unit) + what;
    if (s.noted.value(key, 0) > now)
        return;
    if (s.noted.size() > 500)
        s.noted.removeIf([now](const auto& it) { return it.value() <= now; });
    s.noted.insert(key, now + 10000);
    s.dec->note(QStringLiteral("%1 · %2 · %3 MHz").arg(what, g.text()).arg(double(g.freqHz) / 1e6, 0, 'f', 4));
}

QString RadioManager::rawLog(quint64 id) const
{
    const Sig* s = sig(id);
    if (!s)
        return {};
    struct Line {
        qint64 ms;
        const QString* text;
        bool call;
    };
    QList<Line> all;
    for (const auto& r : s->dec->rawLog())
        all.append({r.ms, &r.text, false});
    if (const Sig* c = sig(s->child))
        for (const auto& r : c->dec->rawLog())
            all.append({r.ms, &r.text, true});
    std::stable_sort(all.begin(), all.end(), [](const Line& a, const Line& b) { return a.ms < b.ms; });
    // Each keeps only its latest lines: from where one has lost its first
    // ones, the other's alone would look as if nothing else happened.
    qint64 from = 0;
    for (const Sig* d : {s, sig(s->child)})
        if (d && d->dec->rawLog().size() >= decode::Decoder::kRawLines)
            from = std::max(from, d->dec->rawLog().first().ms);
    QString out;
    for (const Line& l : std::as_const(all))
        if (l.ms >= from)
            out += QDateTime::fromMSecsSinceEpoch(l.ms).toString(QStringLiteral("HH:mm:ss.zzz"))
               + (l.call ? QStringLiteral(" call ") : QStringLiteral("      ")) + *l.text + QLatin1Char('\n');
    return out;
}

void RadioManager::endFollow(Sig& c, const QString& why)
{
    if (!c.active)
        return;
    c.active = false;
    if (Sig* p = sig(c.parent)) {
        p->endedAt = nowMs();
        p->dec->note(QStringLiteral("call over (%1) · %2").arg(why, c.call.text()));
    }
    replanSoon();
}

// ------------------------------------------------------------ now and then

void RadioManager::tick()
{
    for (Rx* rx : sweepers()) {
        identifyTick(*rx);
        if (!m_sweepOn)
            break;
    }
    scanTick();
    const qint64 now = nowMs();
    for (const auto& s : std::as_const(m_sigs)) {
        if (s->parent) {
            if (!s->active)
                continue;
            // once it has talked: before that, the decoder may still be at the call before
            if (std::fabs(s->dec->frequency() - s->freqHz) < 1 && s->dec->digitalAt() >= s->callSince)
                s->quality = s->dec->statusJson().value(QStringLiteral("quality")).toInt(s->quality);
            Sig* p = sig(s->parent);
            const qint64 talk = s->dec->talkAt(), ended = s->dec->endedAt();
            if (!s->firstTalk && talk >= s->callSince)
                s->firstTalk = talk;
            const bool others = p && !p->waiting.isEmpty();   // sooner when another call waits
            if (s->dec->encryptedNow() && now - s->callSince > 800) {
                if (p)
                    p->skip[s->call.target] = now + 5 * 60000;
                endFollow(*s, QStringLiteral("encrypted"));
            } else if (s->firstTalk && ended >= s->firstTalk && ended + 1000 >= talk && now >= ended + 300) {
                // only an end said after its voice began: a channel tuned to
                // may still be ending the transmission before
                endFollow(*s, QStringLiteral("the voice channel said so"));   // and nobody talked again since
            } else if (now > std::max(s->callSince + (others ? 2500 : 4000), talk + (others ? 1200 : 2500))) {
                // it is over, or cannot be received
                endFollow(*s, talk >= s->callSince ? QStringLiteral("no voice for a moment") : QStringLiteral("no voice heard"));
            }
            continue;
        }
        if (const Rx* rx = rxOf(s->id); rx && m_talk.contains(s->id)) {   // the loudest moment of a transmission
            const VfoState v = rx->sink->states().value(s->id);
            if (v.open)
                m_talk[s->id].peakDb = std::max(m_talk[s->id].peakDb, v.snrDb);
        }
        // what is heard on an open signal goes to its line in the hit list
        if (now - s->lastTouched < 1000 || !rxOf(s->id))
            continue;
        s->lastTouched = now;
        if (const Hit* h = m_hits->at(s->freqHz, 1000))
            if (std::fabs(s->dec->frequency() - s->freqHz) < 1
                && (s->dec->digital() || (!s->cls.result().name.isEmpty() && h->confidence != Hit::Confirmed
                                          && s->cls.result().name != h->modulation)))
                learnFrom(h->id, s->dec, s->cls.result());
    }
    for (const quint64 id : std::as_const(m_order))   // a call that has waited, once the last one is over
        if (Sig* s = sig(id); s && s->follow)
            nextCall(*s, now);
    for (const auto& rx : std::as_const(m_rx))
        if (!rx->running && now >= rx->retryAt) {
            replanSoon();
            break;
        }
}

// ------------------------------------------------------------ analog voice

namespace {
constexpr double kMinTalkMs = 1000;    // shorter: a crackle, a key-up
constexpr qint64 kTalkGapMs = 1500;    // the squelch closing for less is the same transmission
constexpr qint64 kLongestTalkMs = 120000;   // an open carrier: written down every two minutes
} // namespace

void RadioManager::talkBlock(quint64 vfo, const decode::TapBlock& b, const decode::Decoder* dec, Mode mode, const QString& via)
{
    if (b.wfm)
        return;   // broadcast FM: always on
    const double ms = !b.narrow.empty() ? b.narrow.size() * 1000.0 / decode::TapBlock::kNarrowRate
                                        : b.wide.size() * 1000.0 / decode::TapBlock::kWideRate;
    const qint64 now = nowMs();
    if (auto it = m_talk.find(vfo); it != m_talk.end() && std::fabs(it->hz - b.freqHz) > 1) {
        endTalk(vfo, it->hz, dec, mode, via);   // the scan went on to another channel
        m_talk.erase(it);
    }
    if (!b.open && !m_talk.contains(vfo))
        return;   // quiet, as most of the time
    Talk& t = m_talk[vfo];
    if (!t.since) {
        t.since = now;
        t.hz = b.freqHz;
        t.speech.reset();
    }
    if (b.open) {
        t.openMs += ms;
        t.lastOpen = now;
    }
    t.speech.feed(b, mode == Mode::Am);
    if ((!b.open && now - t.lastOpen > kTalkGapMs) || now - t.since > kLongestTalkMs) {
        endTalk(vfo, b.freqHz, dec, mode, via);
        m_talk.remove(vfo);
    }
}

QString RadioManager::channelName(double hz) const
{
    for (const ScanEntry& e : m_scanlist)
        if (!e.name.isEmpty() && !e.isRange() && std::fabs(e.loHz - hz) < 1)
            return e.name;
    if (const Hit* h = m_hits->at(hz, 1000); h && !h->note.isEmpty())
        return h->note;
    for (const ScanEntry& e : m_scanlist)
        if (!e.name.isEmpty() && e.covers(hz))
            return e.name;
    return {};
}

void RadioManager::endTalk(quint64 vfo, double hz, const decode::Decoder* dec, Mode mode, const QString& via)
{
    const Talk t = m_talk.value(vfo);
    if (t.openMs < kMinTalkMs || hz <= 0)
        return;
    // analog voice only: digital voice and data say who and what themselves
    QString tone;
    if (dec && std::fabs(dec->frequency() - hz) < 1) {
        const QString k = dec->kind();
        if (k == QLatin1String("voice") || k == QLatin1String("data") || dec->baud() > 0 || dec->voiceLocked())
            return;
        if (k == QLatin1String("tone"))
            tone = dec->protocol();   // CTCSS / DCS
    }
    const SpeechMeter::Result sp = t.speech.result();
    const bool carrierOnly = sp.known && !sp.speech;   // a signal, but nobody talking
    Event e;
    e.tsMs = t.since;
    e.source = kSourceVoice;
    e.sourceId = QStringLiteral("%1 MHz").arg(hz / 1e6, 0, 'f', 4);
    e.name = channelName(hz);
    e.freqMhz = hz / 1e6;
    QStringList s{(carrierOnly ? QStringLiteral("Carrier only %1 s") : QStringLiteral("Talked %1 s")).arg(t.openMs / 1000, 0, 'f', 1)};
    if (t.peakDb > -90)
        s << QStringLiteral("%1 dB").arg(t.peakDb, 0, 'f', 0);
    s << modeLabel(mode);
    if (!tone.isEmpty())
        s << tone;
    s << via;
    e.summary = s.join(QStringLiteral(" · "));
    QJsonObject p{{QStringLiteral("kind"), QStringLiteral("voice")},
                  {QStringLiteral("duration_s"), std::round(t.openMs / 100) / 10},
                  {QStringLiteral("mode"), modeLabel(mode)},
                  {QStringLiteral("via"), via}};
    if (t.peakDb > -90)
        p.insert(QStringLiteral("level_db"), std::round(t.peakDb));
    if (!tone.isEmpty())
        p.insert(QStringLiteral("tone"), tone);
    if (!e.name.isEmpty())
        p.insert(QStringLiteral("channel"), e.name);
    if (sp.known) {   // no answer: too short to tell, or not measured (wide signals): taken as talk
        p.insert(QStringLiteral("speech"), sp.speech);
        p.insert(QStringLiteral("loudness_spread_db"), std::round(sp.spreadDb * 10) / 10);
        p.insert(QStringLiteral("loudness_range_db"), std::round(sp.rangeDb));
    }
    e.payload = p;
    emit event(e);
}

} // namespace sdrint::radio
