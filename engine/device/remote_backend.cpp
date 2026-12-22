// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "device/remote_backend.h"

#include <QDeadlineTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QWaitCondition>
#include <algorithm>
#include <thread>

namespace sdrint::device {

namespace {

constexpr int kConnectMs = 4000;
constexpr int kAnswerMs = 15000;   // opening or checking a dongle takes a moment
constexpr int kListEveryMs = 2000;

// Connects and says the password. The name of the other computer goes to name.
bool enter(net::Connection& c, const QString& host, quint16 port, const QString& password, QString* name, QString* error)
{
    if (!c.connectTo(host, port, kConnectMs, error))
        return false;
    c.setReadTimeout(kAnswerMs);
    c.setWriteTimeout(kAnswerMs);
    QJsonObject m;
    if (!c.receive(&m) || m.value(QStringLiteral("service")).toString() != QLatin1String("remote-sdr")) {
        *error = QStringLiteral("what answers there is not remote-sdr");
        return false;
    }
    if (m.value(QStringLiteral("protocol")).toInt() != net::kProtocol) {
        *error = QStringLiteral("remote-sdr there is version %1, which does not fit this sdrint: use the same version of both")
                     .arg(m.value(QStringLiteral("version")).toString());
        return false;
    }
    if (m.value(QStringLiteral("password")).toBool() && password.isEmpty()) {
        *error = QStringLiteral("it wants a password");
        return false;
    }
    if (name)
        *name = m.value(QStringLiteral("name")).toString().left(60);
    const QByteArray nonce = m.value(QStringLiteral("nonce")).toString().toLatin1();
    c.send(QJsonObject{{QStringLiteral("cmd"), QStringLiteral("hello")}, {QStringLiteral("proof"), QString::fromLatin1(net::proof(password, nonce))}});
    if (!c.receive(&m)) {
        *error = QStringLiteral("the connection was lost");
        return false;
    }
    if (!m.value(QStringLiteral("ok")).toBool()) {
        *error = m.value(QStringLiteral("error")).toString();
        return false;
    }
    return true;
}

bool ask(net::Connection& c, const QJsonObject& what, QJsonObject* answer, QString* error)
{
    if (!c.send(what) || !c.receive(answer)) {
        *error = QStringLiteral("the connection was lost");
        return false;
    }
    if (!answer->value(QStringLiteral("ok")).toBool()) {
        *error = answer->value(QStringLiteral("error")).toString();
        return false;
    }
    return true;
}

} // namespace

struct RemoteBackend::Remote {
    RemoteSdr sdr;
    QString host;
    quint16 port = 0;
    QString prefix;   // of the ids of its dongles

    QMutex mutex;
    QWaitCondition wake;
    bool stop = false;
    std::shared_ptr<net::Connection> connection;   // the one that lists
    QString status = QStringLiteral("connecting…");
    QList<DongleInfo> dongles;
    QHash<QString, int> open;                      // by us
    QHash<QString, QDeadlineTimer> closed;         // by us, so recently that the list may not know

    // The thread keeps the Remote alive and is not waited for: looking up a
    // name can take long.
    static void run(const std::shared_ptr<Remote>& r)
    {
        while (r->pollOnce()) {
        }
    }

    bool pollOnce()   // a connection, for as long as it lasts; false: stop
    {
        auto c = std::make_shared<net::Connection>();
        {
            const QMutexLocker lock(&mutex);
            if (stop)
                return false;
            connection = c;
        }
        QString name, error;
        if (enter(*c, host, port, sdr.password, &name, &error)) {
            QJsonObject m;
            while (ask(*c, {{QStringLiteral("cmd"), QStringLiteral("list")}}, &m, &error)) {
                take(m.value(QStringLiteral("dongles")).toArray(), name.isEmpty() ? host : name);
                if (!pause(kListEveryMs))
                    return false;
            }
        }
        {
            const QMutexLocker lock(&mutex);
            dongles.clear();
            status = error;
        }
        return pause(kListEveryMs);
    }

    bool pause(int ms)
    {
        const QMutexLocker lock(&mutex);
        if (!stop)
            wake.wait(&mutex, ms);
        return !stop;
    }

    void take(const QJsonArray& a, const QString& computer)
    {
        QList<DongleInfo> l;
        for (const QJsonValue& v : a) {
            const QJsonObject o = v.toObject();
            auto text = [&o](const char* key) { return o.value(QLatin1String(key)).toString().left(500); };
            DongleInfo d;
            d.id = prefix + text("id");
            d.index = int(l.size());
            d.name = text("name");
            d.manufacturer = text("manufacturer");
            d.product = QStringLiteral("%1 on %2").arg(text("product").isEmpty() ? d.name : text("product"), computer);
            d.serial = text("serial");
            d.host = computer;
            d.tuner = text("tuner");
            d.usbSpeed = QStringLiteral("network, %1").arg(sdr.address);
            d.openable = o.value(QStringLiteral("openable")).toBool();
            d.problem = text("problem");
            d.warning = text("warning");
            if (const QString user = text("user"); !user.isEmpty() && d.openable) {
                d.openable = false;
                d.problem = QStringLiteral("in use by sdrint on %1").arg(user);
                d.inUse = true;   // by whom is sorted out in list()
            }
            l.append(d);
        }
        const QMutexLocker lock(&mutex);
        dongles = l;
        status = l.isEmpty() ? QStringLiteral("connected to %1, which has no dongle").arg(computer)
                             : QStringLiteral("connected to %1, dongles: %2").arg(computer).arg(l.size());
    }

    QList<DongleInfo> list()
    {
        const QMutexLocker lock(&mutex);
        QList<DongleInfo> l = dongles;
        for (DongleInfo& d : l) {
            const bool ours = open.value(d.id) > 0;
            if (ours || (d.inUse && closed.contains(d.id) && !closed.value(d.id).hasExpired())) {
                d.openable = true;
                d.problem.clear();
            }
            d.inUse = ours;
        }
        return l;
    }

    void opened(const QString& id)
    {
        const QMutexLocker lock(&mutex);
        ++open[id];
    }
    void let(const QString& id)
    {
        const QMutexLocker lock(&mutex);
        if (--open[id] <= 0)
            open.remove(id);
        closed.insert(id, QDeadlineTimer(2 * kListEveryMs + 1000));
    }
    void end()
    {
        const QMutexLocker lock(&mutex);
        stop = true;
        wake.wakeAll();
        if (connection)
            connection->abort();
    }
};

namespace {

class RemoteHandle : public DeviceHandle {
public:
    RemoteHandle(std::shared_ptr<RemoteBackend::Remote> r, QString id, std::unique_ptr<net::Connection> c)
        : m_remote(std::move(r)), m_id(std::move(id)), m_connection(std::move(c))
    {
        m_remote->opened(m_id);
    }
    ~RemoteHandle() override
    {
        m_connection->abort();
        m_remote->let(m_id);
    }

    bool configure(const TuneConfig& c, QString* error) override
    {
        QJsonObject answer;
        QString why;
        if (ask(*m_connection, {{QStringLiteral("cmd"), QStringLiteral("start")}, {QStringLiteral("rate"), double(c.sampleRate)},
                                {QStringLiteral("hz"), double(c.centerHz)}, {QStringLiteral("gain"), c.gainTenthsDb}, {QStringLiteral("ppm"), c.ppm}},
                &answer, &why))
            return true;
        if (error)
            *error = why;
        return false;
    }

    int readAsync(const SampleCallback& cb) override
    {
        net::Frame type;
        QByteArray data;
        while (m_connection->receive(&type, &data)) {
            if (type == net::Frame::Samples) {
                cb(reinterpret_cast<const uint8_t*>(data.constData()), size_t(data.size()));
                continue;
            }
            const QJsonObject o = QJsonDocument::fromJson(data).object();
            const QMutexLocker lock(&m_mutex);
            m_tuned = o.value(QStringLiteral("tuned")).toInt();
            m_tunedOk = o.value(QStringLiteral("ok")).toBool();
            m_wake.wakeAll();
        }
        const QMutexLocker lock(&m_mutex);
        m_ended = true;
        m_wake.wakeAll();
        return m_cancelled.load() ? 0 : -1;
    }

    void cancel() override
    {
        m_cancelled.store(true);
        m_connection->abort();
    }

    // Returns when the samples from the new frequency begin to arrive: what
    // was under way in the network does not count as received there.
    bool setCenterFrequency(uint32_t hz) override
    {
        if (m_cancelled.load())
            return false;
        const QMutexLocker lock(&m_mutex);
        const int seq = ++m_seq;
        if (!m_connection->send(QJsonObject{{QStringLiteral("cmd"), QStringLiteral("tune")}, {QStringLiteral("hz"), double(hz)}, {QStringLiteral("seq"), seq}}))
            return false;
        const QDeadlineTimer deadline(2000);
        while (m_tuned != seq && !m_ended && !deadline.hasExpired())
            m_wake.wait(&m_mutex, deadline);
        return m_tuned == seq && m_tunedOk;
    }

private:
    std::shared_ptr<RemoteBackend::Remote> m_remote;
    QString m_id;
    std::unique_ptr<net::Connection> m_connection;
    std::atomic<bool> m_cancelled{false};
    QMutex m_mutex;
    QWaitCondition m_wake;
    int m_seq = 0, m_tuned = 0;
    bool m_tunedOk = false, m_ended = false;
};

} // namespace

RemoteBackend::~RemoteBackend() { setRemotes({}); }

void RemoteBackend::setRemotes(const QList<RemoteSdr>& remotes)
{
    const QMutexLocker lock(&m_mutex);
    std::vector<std::shared_ptr<Remote>> next;
    for (const RemoteSdr& s : remotes) {
        QString host;
        quint16 port = 0;
        if (!net::parseAddress(s.address, &host, &port))
            continue;
        const QString prefix = QStringLiteral("remote:%1:%2/").arg(host.toLower()).arg(port);
        std::shared_ptr<Remote> r;
        bool twice = false;
        for (const auto& n : next)
            twice |= n->prefix == prefix;
        if (twice)
            continue;
        for (const auto& old : m_remotes)
            if (old->prefix == prefix && old->sdr == s)
                r = old;
        if (!r) {
            r = std::make_shared<Remote>();
            r->sdr = s;
            r->host = host;
            r->port = port;
            r->prefix = prefix;
            std::thread([r] { Remote::run(r); }).detach();
        }
        next.push_back(r);
    }
    for (const auto& old : m_remotes)
        if (std::find(next.begin(), next.end(), old) == next.end())
            old->end();
    m_remotes = std::move(next);
}

QString RemoteBackend::status(const QString& address) const
{
    const QMutexLocker lock(&m_mutex);
    for (const auto& r : m_remotes) {
        if (r->sdr.address == address) {
            const QMutexLocker l(&r->mutex);
            return r->status;
        }
    }
    return {};
}

QList<DongleInfo> RemoteBackend::enumerate()
{
    const QMutexLocker lock(&m_mutex);
    QList<DongleInfo> out;
    for (const auto& r : m_remotes)
        out += r->list();
    return out;
}

std::unique_ptr<DeviceHandle> RemoteBackend::open(const QString& id, QString* error)
{
    std::shared_ptr<Remote> r;
    {
        const QMutexLocker lock(&m_mutex);
        for (const auto& x : m_remotes)
            if (id.startsWith(x->prefix))
                r = x;
    }
    QString why = QStringLiteral("The dongle is not connected");
    if (r) {
        auto c = std::make_unique<net::Connection>();
        QJsonObject answer;
        if (enter(*c, r->host, r->port, r->sdr.password, nullptr, &why)
            && ask(*c, {{QStringLiteral("cmd"), QStringLiteral("open")}, {QStringLiteral("id"), id.mid(r->prefix.size())}}, &answer, &why))
            return std::make_unique<RemoteHandle>(r, id, std::move(c));
    }
    if (error)
        *error = r ? QStringLiteral("%1: %2").arg(r->sdr.address, why) : why;
    return nullptr;
}

} // namespace sdrint::device
