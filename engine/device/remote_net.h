// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// The connection between sdrint and remote-sdr: blocking TCP, with one thread
// reading and others writing.
//
// Everything is sent as frames: one byte of type, four bytes of length (low
// byte first), the contents. A Message is a JSON object, Samples are the bytes
// of the dongle (8 bit I and Q). The server speaks first:
//   server  {"service":"remote-sdr","protocol":1,"name":...,"version":...,"nonce":hex,"password":bool}
//   client  {"cmd":"hello","proof":HMAC-SHA256(password, nonce) in hex}
//   server  {"ok":true}  or, to this and all that follows, {"ok":false,"error":...}
// Then either, again and again:
//   client  {"cmd":"list"}                        -> {"ok":true,"dongles":[...]}
// or, for a connection that receives from a dongle:
//   client  {"cmd":"open","id":...}               -> {"ok":true}
//   client  {"cmd":"start","rate":,"hz":,"gain":,"ppm":} -> {"ok":true}, then Samples
//   client  {"cmd":"tune","hz":,"seq":}           -> {"tuned":seq,"ok":bool} among the Samples:
//                                                    those before it are from the old frequency
// Closing the connection lets go of the dongle.
//
// The password is never sent, but nothing is encrypted.
#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QMutex>
#include <QString>
#include <atomic>
#include <cstdint>

namespace sdrint::device::net {

constexpr int kProtocol = 1;
constexpr quint16 kDefaultPort = 47800;
constexpr uint32_t kMaxMessage = 256 * 1024;
constexpr uint32_t kMaxSamples = 4 * 1024 * 1024;

enum class Frame : uint8_t { Message = 1, Samples = 2 };

void startup();   // Windows wants its sockets switched on; does nothing elsewhere

using Socket = std::intptr_t;
constexpr Socket kNoSocket = -1;

// "host", "host:port", "1.2.3.4:port", "[v6]:port"
bool parseAddress(const QString& text, QString* host, quint16* port);
QByteArray proof(const QString& password, const QByteArray& nonce);

class Connection {
public:
    Connection() = default;
    explicit Connection(Socket s);
    ~Connection();   // no other thread may use it any more
    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;

    bool connectTo(const QString& host, quint16 port, int timeoutMs, QString* error);
    void setReadTimeout(int ms);    // 0: none
    void setWriteTimeout(int ms);
    QString peer() const;           // its address

    bool send(Frame type, const char* data, size_t size);
    bool send(const QJsonObject& message);
    bool receive(Frame* type, QByteArray* contents);   // false: closed, broken or too slow
    bool receive(QJsonObject* message);                // anything else is an error

    // Ends what any thread is doing with it. Thread-safe.
    void abort();
    bool aborted() const { return m_aborted.load(); }

private:
    bool readAll(char* to, size_t size);
    bool writeAll(const char* from, size_t size);

    std::atomic<Socket> m_socket{kNoSocket};
    std::atomic<bool> m_aborted{false};
    QMutex m_write;
};

class Listener {
public:
    ~Listener() { close(); }
    bool listen(const QString& address, quint16 port, QString* error);   // empty address: all
    Socket accept();   // kNoSocket after close(); looks for that a few times a second
    void close();
    quint16 port() const { return m_port; }

private:
    std::atomic<bool> m_closed{false};
    QList<Socket> m_sockets;
    quint16 m_port = 0;
};

} // namespace sdrint::device::net
