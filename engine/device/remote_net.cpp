// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#ifdef _WIN32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

#include "device/remote_net.h"

#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QJsonDocument>
#include <QMessageAuthenticationCode>
#include <algorithm>
#include <cstring>
#include <mutex>

namespace sdrint::device::net {

namespace {

#ifdef _WIN32
using Native = SOCKET;
int lastError() { return WSAGetLastError(); }
void closeNative(Native s) { ::closesocket(s); }
bool connecting(int e) { return e == WSAEWOULDBLOCK; }
bool interrupted(int) { return false; }
int pollOne(Native s, short events, int ms)
{
    WSAPOLLFD p{s, events, 0};
    return ::WSAPoll(&p, 1, ms);
}
void setBlocking(Native s, bool on)
{
    u_long v = on ? 0 : 1;
    ::ioctlsocket(s, FIONBIO, &v);
}
constexpr int kBothWays = SD_BOTH;
constexpr int kSendFlags = 0;
#else
using Native = int;
int lastError() { return errno; }
void closeNative(Native s) { ::close(s); }
bool connecting(int e) { return e == EINPROGRESS; }
bool interrupted(int e) { return e == EINTR; }
int pollOne(Native s, short events, int ms)
{
    pollfd p{s, events, 0};
    return ::poll(&p, 1, ms);
}
void setBlocking(Native s, bool on)
{
    const int f = ::fcntl(s, F_GETFL, 0);
    ::fcntl(s, F_SETFL, on ? f & ~O_NONBLOCK : f | O_NONBLOCK);
}
constexpr int kBothWays = SHUT_RDWR;
#ifdef MSG_NOSIGNAL
constexpr int kSendFlags = MSG_NOSIGNAL;
#else
constexpr int kSendFlags = 0;
#endif
#endif

void setOption(Native s, int level, int name, int value)
{
    ::setsockopt(s, level, name, reinterpret_cast<const char*>(&value), sizeof value);
}

void setTimeout(Native s, int name, int ms)
{
#ifdef _WIN32
    const DWORD v = DWORD(ms);
#else
    timeval v{};
    v.tv_sec = ms / 1000;
    v.tv_usec = (ms % 1000) * 1000;
#endif
    ::setsockopt(s, SOL_SOCKET, name, reinterpret_cast<const char*>(&v), sizeof v);
}

void prepare(Native s)
{
    setOption(s, IPPROTO_TCP, TCP_NODELAY, 1);
    setOption(s, SOL_SOCKET, SO_KEEPALIVE, 1);
#ifdef SO_NOSIGPIPE
    setOption(s, SOL_SOCKET, SO_NOSIGPIPE, 1);
#endif
}

} // namespace

void startup()
{
#ifdef _WIN32
    static std::once_flag once;
    std::call_once(once, [] {
        WSADATA d;
        ::WSAStartup(MAKEWORD(2, 2), &d);
    });
#endif
}

bool parseAddress(const QString& text, QString* host, quint16* port)
{
    const QString t = text.trimmed();
    QString h = t, p;
    if (t.startsWith(QLatin1Char('['))) {
        const qsizetype end = t.indexOf(QLatin1Char(']'));
        if (end < 0)
            return false;
        h = t.mid(1, end - 1);
        const QString rest = t.mid(end + 1);
        if (!rest.isEmpty() && !rest.startsWith(QLatin1Char(':')))
            return false;
        p = rest.mid(1);
    } else if (t.count(QLatin1Char(':')) == 1) {   // more of them: an IPv6 address
        h = t.section(QLatin1Char(':'), 0, 0);
        p = t.section(QLatin1Char(':'), 1);
        if (p.isEmpty())
            return false;
    }
    bool ok = true;
    const uint n = p.isEmpty() ? kDefaultPort : p.toUInt(&ok);
    for (const QChar c : h)
        if (c.isSpace() || c == QLatin1Char('/') || c == QLatin1Char('|'))
            return false;
    if (h.isEmpty() || !ok || n < 1 || n > 65535)
        return false;
    *host = h;
    *port = quint16(n);
    return true;
}

QByteArray proof(const QString& password, const QByteArray& nonce)
{
    return QMessageAuthenticationCode::hash(nonce, password.toUtf8(), QCryptographicHash::Sha256).toHex();
}

// ------------------------------------------------------------ Connection

Connection::Connection(Socket s) : m_socket(s)
{
    if (s != kNoSocket)
        prepare(Native(s));
}

Connection::~Connection()
{
    const Socket s = m_socket.exchange(kNoSocket);
    if (s != kNoSocket)
        closeNative(Native(s));
}

bool Connection::connectTo(const QString& host, quint16 port, int timeoutMs, QString* error)
{
    startup();
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* list = nullptr;
    if (::getaddrinfo(host.toUtf8().constData(), QByteArray::number(port).constData(), &hints, &list) != 0 || !list) {
        *error = QStringLiteral("there is no computer called %1 on the network").arg(host);
        return false;
    }
    *error = QStringLiteral("%1 does not answer on port %2. Is remote-sdr running there, and does its firewall allow it?").arg(host).arg(port);
    const QDeadlineTimer deadline(timeoutMs);
    for (addrinfo* a = list; a && !m_aborted.load() && !deadline.hasExpired(); a = a->ai_next) {
        const Native s = ::socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (Socket(s) == kNoSocket)
            continue;
        prepare(s);
        setBlocking(s, false);
        bool ok = ::connect(s, a->ai_addr, int(a->ai_addrlen)) == 0;
        if (!ok && connecting(lastError())) {
            int ready = 0;
            while (!ready && !m_aborted.load() && !deadline.hasExpired())
                ready = pollOne(s, POLLOUT, int(std::min<qint64>(200, deadline.remainingTime())));
            int e = 0;
            socklen_t size = sizeof e;
            ok = ready > 0 && ::getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&e), &size) == 0 && e == 0;
        }
        if (ok) {
            setBlocking(s, true);
            m_socket.store(Socket(s));
            if (m_aborted.load())
                abort();   // it came before there was a socket
            error->clear();
            break;
        }
        closeNative(s);
    }
    ::freeaddrinfo(list);
    return m_socket.load() != kNoSocket && !m_aborted.load();
}

void Connection::setReadTimeout(int ms) { setTimeout(Native(m_socket.load()), SO_RCVTIMEO, ms); }
void Connection::setWriteTimeout(int ms) { setTimeout(Native(m_socket.load()), SO_SNDTIMEO, ms); }

QString Connection::peer() const
{
    sockaddr_storage a{};
    socklen_t size = sizeof a;
    char name[128] = "";
    if (::getpeername(Native(m_socket.load()), reinterpret_cast<sockaddr*>(&a), &size) != 0
        || ::getnameinfo(reinterpret_cast<sockaddr*>(&a), size, name, sizeof name, nullptr, 0, NI_NUMERICHOST) != 0)
        return QStringLiteral("?");
    QString s = QString::fromLatin1(name);
    if (s.startsWith(QLatin1String("::ffff:")))
        s = s.mid(7);
    return s;
}

void Connection::abort()
{
    m_aborted.store(true);
    const Socket s = m_socket.load();
    if (s != kNoSocket)
        ::shutdown(Native(s), kBothWays);
}

bool Connection::writeAll(const char* from, size_t size)
{
    while (size) {
        if (m_aborted.load() || m_socket.load() == kNoSocket)
            return false;
        const auto n = ::send(Native(m_socket.load()), from, int(std::min<size_t>(size, 1 << 20)), kSendFlags);
        if (n <= 0) {
            if (n < 0 && interrupted(lastError()))
                continue;
            abort();   // part of a frame may be out: nothing can follow it
            return false;
        }
        from += n;
        size -= size_t(n);
    }
    return true;
}

bool Connection::readAll(char* to, size_t size)
{
    while (size) {
        if (m_aborted.load() || m_socket.load() == kNoSocket)
            return false;
        const auto n = ::recv(Native(m_socket.load()), to, int(std::min<size_t>(size, 1 << 20)), 0);
        if (n <= 0) {
            if (n < 0 && interrupted(lastError()))
                continue;
            return false;
        }
        to += n;
        size -= size_t(n);
    }
    return true;
}

bool Connection::send(Frame type, const char* data, size_t size)
{
    const char head[5] = {char(type), char(size & 0xFF), char(size >> 8 & 0xFF), char(size >> 16 & 0xFF), char(size >> 24 & 0xFF)};
    const QMutexLocker lock(&m_write);
    return writeAll(head, sizeof head) && writeAll(data, size);
}

bool Connection::send(const QJsonObject& message)
{
    const QByteArray b = QJsonDocument(message).toJson(QJsonDocument::Compact);
    return send(Frame::Message, b.constData(), size_t(b.size()));
}

bool Connection::receive(Frame* type, QByteArray* contents)
{
    unsigned char head[5];
    if (!readAll(reinterpret_cast<char*>(head), sizeof head))
        return false;
    const uint32_t size = uint32_t(head[1]) | uint32_t(head[2]) << 8 | uint32_t(head[3]) << 16 | uint32_t(head[4]) << 24;
    *type = Frame(head[0]);
    if ((*type != Frame::Message || size > kMaxMessage) && (*type != Frame::Samples || size > kMaxSamples))
        return false;   // not one of ours
    contents->resize(qsizetype(size));
    return readAll(contents->data(), size);
}

bool Connection::receive(QJsonObject* message)
{
    Frame t;
    QByteArray b;
    if (!receive(&t, &b) || t != Frame::Message)
        return false;
    const QJsonDocument d = QJsonDocument::fromJson(b);
    *message = d.object();
    return d.isObject();
}

// ------------------------------------------------------------ Listener

bool Listener::listen(const QString& address, quint16 port, QString* error)
{
    startup();
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE;
    addrinfo* list = nullptr;
    const QByteArray a = address.toUtf8();
    if (::getaddrinfo(a.isEmpty() ? nullptr : a.constData(), QByteArray::number(port).constData(), &hints, &list) != 0) {
        *error = QStringLiteral("%1 is not an address of this computer").arg(address);
        return false;
    }
    m_port = port;
    for (addrinfo* i = list; i; i = i->ai_next) {
        if (i->ai_family != AF_INET && i->ai_family != AF_INET6)
            continue;
        const Native s = ::socket(i->ai_family, i->ai_socktype, i->ai_protocol);
        if (Socket(s) == kNoSocket)
            continue;
#ifdef _WIN32
        setOption(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, 1);
#else
        setOption(s, SOL_SOCKET, SO_REUSEADDR, 1);   // start again without waiting for old connections
#endif
        if (i->ai_family == AF_INET6)
            setOption(s, IPPROTO_IPV6, IPV6_V6ONLY, 1);   // IPv4 has a socket of its own
        if (port == 0 && m_port != 0) {   // any port, but the same one for both
            if (i->ai_family == AF_INET6)
                reinterpret_cast<sockaddr_in6*>(i->ai_addr)->sin6_port = htons(m_port);
            else
                reinterpret_cast<sockaddr_in*>(i->ai_addr)->sin_port = htons(m_port);
        }
        if (::bind(s, i->ai_addr, int(i->ai_addrlen)) != 0 || ::listen(s, 16) != 0) {
            closeNative(s);
            continue;
        }
        if (m_port == 0) {
            sockaddr_storage b{};
            socklen_t size = sizeof b;
            ::getsockname(s, reinterpret_cast<sockaddr*>(&b), &size);
            m_port = ntohs(b.ss_family == AF_INET6 ? reinterpret_cast<sockaddr_in6*>(&b)->sin6_port
                                                   : reinterpret_cast<sockaddr_in*>(&b)->sin_port);
        }
        setBlocking(s, false);
        m_sockets.append(Socket(s));
    }
    ::freeaddrinfo(list);
    if (m_sockets.isEmpty())
        *error = QStringLiteral("port %1 cannot be used: is remote-sdr running already?").arg(port);
    return !m_sockets.isEmpty();
}

Socket Listener::accept()
{
    while (!m_closed.load()) {
#ifdef _WIN32
        WSAPOLLFD p[8];
#else
        pollfd p[8];
#endif
        const int n = int(std::min<qsizetype>(8, m_sockets.size()));
        for (int i = 0; i < n; ++i) {
            p[i].fd = Native(m_sockets[i]);
            p[i].events = POLLIN;
            p[i].revents = 0;
        }
#ifdef _WIN32
        const int ready = ::WSAPoll(p, ULONG(n), 250);
#else
        const int ready = ::poll(p, nfds_t(n), 250);
#endif
        if (ready <= 0)
            continue;
        for (int i = 0; i < n; ++i) {
            if (!p[i].revents)
                continue;
            const Native s = ::accept(Native(m_sockets[i]), nullptr, nullptr);
            if (Socket(s) != kNoSocket) {
                setBlocking(s, true);
                return Socket(s);
            }
        }
    }
    for (const Socket s : std::as_const(m_sockets))
        closeNative(Native(s));
    m_sockets.clear();
    return kNoSocket;
}

void Listener::close() { m_closed.store(true); }

} // namespace sdrint::device::net
