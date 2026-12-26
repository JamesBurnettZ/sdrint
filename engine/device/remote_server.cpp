// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "device/remote_server.h"

#include <QDeadlineTimer>
#include <QJsonArray>
#include <QRandomGenerator>
#include <QThread>
#include <QWaitCondition>
#include <algorithm>
#include <chrono>
#include <deque>

namespace sdrint::device {

namespace {

constexpr int kAnswerMs = 10000;    // a client has to say what it wants within this
constexpr int kIdleMs = 60000;      // and one that lists the dongles asks again
constexpr int kWriteMs = 10000;
constexpr int kMaxClients = 64;
// A dongle that sends nothing for this long is stuck: reset its USB, as
// unplugging it would. Less than sdrint's own 5 s, so it is done first.
constexpr int kStallMs = 4000;

qint64 nowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

QJsonObject yes() { return {{QStringLiteral("ok"), true}}; }
QJsonObject no(const QString& why) { return {{QStringLiteral("ok"), false}, {QStringLiteral("error"), why}}; }

bool sameText(const QByteArray& a, const QByteArray& b)   // takes as long whatever differs
{
    if (a.size() != b.size())
        return false;
    int d = 0;
    for (qsizetype i = 0; i < a.size(); ++i)
        d |= a[i] ^ b[i];
    return d == 0;
}

// What is on its way to a client. A network that is too slow loses samples;
// they do not pile up, and answers are never lost.
class Outbox {
public:
    explicit Outbox(size_t limit) : m_limit(limit) {}

    bool samples(const uint8_t* p, size_t n)
    {
        const QMutexLocker lock(&m_mutex);
        if (m_bytes + n > m_limit)
            return false;
        m_items.push_back({net::Frame::Samples, QByteArray(reinterpret_cast<const char*>(p), qsizetype(n)), {}});
        m_bytes += n;
        m_wake.wakeOne();
        return true;
    }
    void message(const QJsonObject& o)
    {
        const QMutexLocker lock(&m_mutex);
        m_items.push_back({net::Frame::Message, {}, o});
        m_wake.wakeOne();
    }
    void close()
    {
        const QMutexLocker lock(&m_mutex);
        m_closed = true;
        m_wake.wakeAll();
    }
    void sendTo(net::Connection& c)   // until close() or the connection ends
    {
        for (;;) {
            Item i;
            {
                const QMutexLocker lock(&m_mutex);
                while (!m_closed && m_items.empty())
                    m_wake.wait(&m_mutex);
                if (m_closed)
                    return;
                i = std::move(m_items.front());
                m_items.pop_front();
                m_bytes -= size_t(i.samples.size());
            }
            if (!(i.type == net::Frame::Samples ? c.send(i.type, i.samples.constData(), size_t(i.samples.size())) : c.send(i.message)))
                return;
        }
    }

private:
    struct Item {
        net::Frame type = net::Frame::Message;
        QByteArray samples;
        QJsonObject message;
    };
    const size_t m_limit;
    QMutex m_mutex;
    QWaitCondition m_wake;
    std::deque<Item> m_items;
    size_t m_bytes = 0;
    bool m_closed = false;
};

} // namespace

RemoteServer::RemoteServer(DeviceBackend* backend, Options options, Log log)
    : m_backend(backend), m_options(std::move(options)), m_log(std::move(log))
{
}

RemoteServer::~RemoteServer() { stop(); }

void RemoteServer::say(const QString& s) const
{
    if (m_log)
        m_log(s);
}

bool RemoteServer::start(QString* error)
{
    if (!m_listener.listen(m_options.address, m_options.port, error))
        return false;
    m_accept = std::thread([this] { acceptLoop(); });
    return true;
}

void RemoteServer::stop()
{
    m_listener.close();
    if (m_accept.joinable())
        m_accept.join();
}

void RemoteServer::acceptLoop()
{
    for (;;) {
        const net::Socket s = m_listener.accept();
        for (auto it = m_clients.begin(); it != m_clients.end();) {
            if (!(*it)->done.load()) {
                ++it;
                continue;
            }
            (*it)->thread.join();
            it = m_clients.erase(it);
        }
        if (s == net::kNoSocket)
            break;
        auto c = std::make_unique<Client>(s);
        if (m_clients.size() >= size_t(kMaxClients))
            continue;   // closes it
        Client* p = c.get();
        p->thread = std::thread([this, p] {
            serve(p->connection);
            p->connection.abort();
            p->done.store(true);
        });
        m_clients.push_back(std::move(c));
    }
    for (auto& c : m_clients)
        c->connection.abort();
    for (auto& c : m_clients)
        c->thread.join();
    m_clients.clear();
}

void RemoteServer::serve(net::Connection& c)
{
    const QString peer = c.peer();
    c.setReadTimeout(kAnswerMs);
    c.setWriteTimeout(kWriteMs);
    QByteArray nonce(16, '\0');
    QRandomGenerator::system()->fillRange(reinterpret_cast<quint32*>(nonce.data()), 4);
    nonce = nonce.toHex();
    QJsonObject m;
    if (!c.send(QJsonObject{{QStringLiteral("service"), QStringLiteral("remote-sdr")},
                            {QStringLiteral("protocol"), net::kProtocol},
                            {QStringLiteral("name"), m_options.name},
                            {QStringLiteral("version"), m_options.version},
                            {QStringLiteral("nonce"), QString::fromLatin1(nonce)},
                            {QStringLiteral("password"), !m_options.password.isEmpty()}})
        || !c.receive(&m) || m.value(QStringLiteral("cmd")).toString() != QLatin1String("hello"))
        return;
    if (!m_options.password.isEmpty()
        && !sameText(m.value(QStringLiteral("proof")).toString().toLatin1(), net::proof(m_options.password, nonce))) {
        say(QStringLiteral("%1: wrong password").arg(peer));
        QThread::msleep(1000);   // not a quick way to try many
        c.send(no(QStringLiteral("wrong password")));
        return;
    }
    if (!c.send(yes()))
        return;
    c.setReadTimeout(kIdleMs);
    while (c.receive(&m)) {
        const QString cmd = m.value(QStringLiteral("cmd")).toString();
        if (cmd == QLatin1String("list")) {
            if (!c.send(QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("dongles"), list()}}))
                return;
        } else if (cmd == QLatin1String("open")) {
            receiveFrom(c, peer, m.value(QStringLiteral("id")).toString());
            return;
        } else {
            c.send(no(QStringLiteral("unknown command")));
            return;
        }
    }
}

QJsonArray RemoteServer::list()
{
    const QMutexLocker lock(&m_mutex);
    if (!m_listed.isValid() || m_listed.elapsed() > 1000) {
        m_dongles = m_backend->enumerate();
        m_listed.start();
    }
    QJsonArray out;
    for (const DongleInfo& d : std::as_const(m_dongles)) {
        if (!d.supported)
            continue;
        out.append(QJsonObject{{QStringLiteral("id"), d.id},
                               {QStringLiteral("name"), d.name},
                               {QStringLiteral("manufacturer"), d.manufacturer},
                               {QStringLiteral("product"), d.product},
                               {QStringLiteral("serial"), d.serial},
                               {QStringLiteral("tuner"), d.tuner},
                               {QStringLiteral("openable"), d.openable},
                               {QStringLiteral("problem"), d.problem},
                               {QStringLiteral("warning"), d.warning},
                               {QStringLiteral("user"), m_users.value(d.id)}});
    }
    return out;
}

void RemoteServer::receiveFrom(net::Connection& c, const QString& peer, const QString& id)
{
    QString error;
    std::unique_ptr<DeviceHandle> handle;
    {
        const QMutexLocker lock(&m_mutex);
        if (m_users.contains(id))
            error = QStringLiteral("in use by sdrint on %1").arg(m_users.value(id));
        else
            m_users.insert(id, peer);
    }
    if (!error.isEmpty()) {
        c.send(no(error));
        return;
    }
    struct Release {   // last of all, once the dongle is closed
        RemoteServer* s;
        QString id;
        ~Release()
        {
            const QMutexLocker lock(&s->m_mutex);
            s->m_users.remove(id);
        }
    } release{this, id};

    handle = m_backend->open(id, &error);
    if (!handle) {
        c.send(no(error));
        return;
    }
    QJsonObject m;
    c.setReadTimeout(kAnswerMs);
    if (!c.send(yes()) || !c.receive(&m) || m.value(QStringLiteral("cmd")).toString() != QLatin1String("start"))
        return;
    TuneConfig cfg;
    const double rate = m.value(QStringLiteral("rate")).toDouble(), hz = m.value(QStringLiteral("hz")).toDouble();
    if (!(rate >= 225001 && rate <= 3200000) || !(hz > 0 && hz < 4294967295.0)) {
        c.send(no(QStringLiteral("bad sample rate or frequency")));
        return;
    }
    cfg.sampleRate = uint32_t(rate);
    cfg.centerHz = uint32_t(hz);
    cfg.gainTenthsDb = std::clamp(m.value(QStringLiteral("gain")).toInt(-1), -1, 1000);
    cfg.ppm = std::clamp(m.value(QStringLiteral("ppm")).toInt(), -1000, 1000);
    if (!handle->configure(cfg, &error)) {
        c.send(no(error));
        return;
    }
    if (!c.send(yes()))
        return;
    say(QStringLiteral("%1: receiving from %2 at %3 MHz, %4 MS/s").arg(peer, id).arg(hz / 1e6, 0, 'f', 4).arg(rate / 1e6, 0, 'f', 3));

    Outbox out(size_t(cfg.sampleRate) * 2);   // a second
    std::atomic<bool> ended{false};
    std::atomic<quint64> lost{0};
    std::atomic<qint64> lastSample{nowMs()};
    std::atomic<bool> stalled{false}, watching{true};
    std::thread writer([&] {
        out.sendTo(c);
        c.abort();
    });
    std::thread reader([&] {
        const int r = handle->readAsync([&](const uint8_t* p, size_t n) {
            if (n)
                lastSample.store(nowMs(), std::memory_order_relaxed);
            if (!out.samples(p, n) && lost.fetch_add(n) == 0)
                say(QStringLiteral("%1: the network is too slow for this many samples, some are lost").arg(peer));
        });
        if (r < 0 && !stalled.load())
            say(QStringLiteral("%1: the dongle %2 was disconnected or stopped responding").arg(peer, id));
        ended.store(true);
        c.abort();
    });
    std::thread watchdog([&] {
        while (watching.load() && !ended.load()) {
            QThread::msleep(250);
            const qint64 quiet = nowMs() - lastSample.load(std::memory_order_relaxed);
            if (quiet > kStallMs && watching.load() && !ended.load()) {
                say(QStringLiteral("%1: the dongle %2 sent no samples for %3 s; resetting its USB connection")
                        .arg(peer, id).arg(quiet / 1000));
                stalled.store(true);
                handle->forceRelease();   // the read ends, and so does this stream
                break;
            }
        }
    });
    c.setReadTimeout(0);
    while (c.receive(&m)) {
        if (m.value(QStringLiteral("cmd")).toString() != QLatin1String("tune"))
            break;
        const double to = m.value(QStringLiteral("hz")).toDouble();
        const bool ok = to > 0 && to < 4294967295.0 && handle->setCenterFrequency(uint32_t(to));
        out.message(QJsonObject{{QStringLiteral("tuned"), m.value(QStringLiteral("seq"))}, {QStringLiteral("ok"), ok}});
    }
    c.abort();
    out.close();
    writer.join();
    watching.store(false);
    watchdog.join();
    handle->cancel();
    const QDeadlineTimer deadline(3000);
    while (!ended.load() && !deadline.hasExpired())
        QThread::msleep(5);
    if (!ended.load())
        handle->forceRelease();   // it does not react: reset it
    reader.join();
    handle.reset();
    say(QStringLiteral("%1: done with %2%3").arg(peer, id,
        lost.load() ? QStringLiteral(" (%1 s of samples lost)").arg(double(lost.load()) / 2 / rate, 0, 'f', 1) : QString()));
}

} // namespace sdrint::device
