// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// remote-sdr and sdrint's side of it, over the loopback network.
#include "device/remote_backend.h"
#include "device/remote_server.h"
#include "fake_backend.h"

#include <QtTest>
#include <thread>

using namespace sdrint::device;
using sdrint::test::FakeBackend;

class TestRemote : public QObject {
    Q_OBJECT
    static std::unique_ptr<RemoteServer> serve(FakeBackend* b, const QString& password = {})
    {
        RemoteServer::Options o;
        o.name = QStringLiteral("attic");
        o.password = password;
        o.address = QStringLiteral("127.0.0.1");
        o.port = 0;   // any
        auto s = std::make_unique<RemoteServer>(b, o, RemoteServer::Log());
        QString error;
        return s->start(&error) ? std::move(s) : nullptr;
    }
    static QString at(const RemoteServer& s) { return QStringLiteral("127.0.0.1:%1").arg(s.port()); }

private slots:
    void addresses()
    {
        QString h;
        quint16 p = 0;
        QVERIFY(net::parseAddress(QStringLiteral(" radio-pi "), &h, &p) && h == QLatin1String("radio-pi") && p == net::kDefaultPort);
        QVERIFY(net::parseAddress(QStringLiteral("10.0.0.2:99"), &h, &p) && h == QLatin1String("10.0.0.2") && p == 99);
        QVERIFY(net::parseAddress(QStringLiteral("[fe80::1]:99"), &h, &p) && h == QLatin1String("fe80::1") && p == 99);
        QVERIFY(net::parseAddress(QStringLiteral("fe80::1"), &h, &p) && h == QLatin1String("fe80::1") && p == net::kDefaultPort);
        for (const char* bad : {"", "a:", "a:0", "a:70000", "a:x", "http://a", "[::1", "a b"})
            QVERIFY2(!net::parseAddress(QLatin1String(bad), &h, &p), bad);
    }

    void receives()
    {
        FakeBackend dongles(2);
        auto server = serve(&dongles, QStringLiteral("geheim"));
        QVERIFY(server);
        RemoteBackend b;
        b.setRemotes({{at(*server), QStringLiteral("geheim")}});
        QTRY_COMPARE(b.enumerate().size(), 2);
        const DongleInfo d = b.enumerate().at(1);
        QVERIFY(RemoteBackend::isRemote(d.id) && d.openable && !d.inUse);
        QVERIFY(d.displayName().contains(QLatin1String("attic")));
        QVERIFY(!dongles.isOpen(1));

        QString error;
        auto h = b.open(d.id, &error);
        QVERIFY2(h, qPrintable(error));
        QVERIFY(h->configure(TuneConfig(), &error));
        QVERIFY(dongles.isOpen(1));
        QVERIFY(b.enumerate().at(1).inUse && b.enumerate().at(1).openable);
        QVERIFY(!b.open(d.id, &error));   // one at a time
        std::atomic<int> bytes{0}, tag{0}, result{1};
        std::thread t([&] {
            result.store(h->readAsync([&](const uint8_t* p, size_t n) {
                tag.store(p[0]);
                bytes.fetch_add(int(n));
            }));
        });
        QTRY_VERIFY(bytes.load() > 5000);
        QCOMPARE(tag.load(), 11);
        QVERIFY(!h->setCenterFrequency(100000000));   // the fake cannot: that comes back too
        h->cancel();
        t.join();
        QCOMPARE(result.load(), 0);
        h.reset();
        QTRY_VERIFY(!dongles.isOpen(1));
        QVERIFY(b.enumerate().at(1).openable);   // at once, although the last list says it is in use
    }

    void wrongPassword()
    {
        FakeBackend dongles(1);
        auto server = serve(&dongles, QStringLiteral("geheim"));
        QVERIFY(server);
        RemoteBackend b;
        b.setRemotes({{at(*server), QStringLiteral("falsch")}});
        QTRY_VERIFY_WITH_TIMEOUT(b.status(at(*server)).contains(QLatin1String("wrong password")), 8000);
        QVERIFY(b.enumerate().isEmpty());
        QString error;
        QVERIFY(!b.open(QStringLiteral("remote:%1/fake:0").arg(at(*server)), &error));
        QVERIFY(!dongles.isOpen(0));
    }

    void dongleOrServerLost()
    {
        FakeBackend dongles(1);
        auto server = serve(&dongles);
        QVERIFY(server);
        RemoteBackend b;
        b.setRemotes({{at(*server), {}}});
        QTRY_COMPARE(b.enumerate().size(), 1);
        for (const bool unplug : {true, false}) {
            dongles.setPresent(0, true);
            QString error;
            std::unique_ptr<DeviceHandle> h;
            QTRY_VERIFY((h = b.open(QStringLiteral("remote:%1/fake:0").arg(at(*server)), &error)) != nullptr);
            QVERIFY(h->configure(TuneConfig(), &error));
            std::atomic<int> bytes{0}, result{1};
            std::thread t([&] { result.store(h->readAsync([&](const uint8_t*, size_t n) { bytes.fetch_add(int(n)); })); });
            QTRY_VERIFY(bytes.load() > 0);
            if (unplug)
                dongles.setPresent(0, false);
            else
                server->stop();
            t.join();
            QVERIFY(result.load() < 0);
        }
        QTRY_VERIFY_WITH_TIMEOUT(b.enumerate().isEmpty(), 8000);
    }
};

QTEST_GUILESS_MAIN(TestRemote)
#include "test_remote.moc"
