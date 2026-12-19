// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "services/notifier.h"

#include "core/app_paths.h"
#include "engine.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QtTest>

using namespace sdrint;
using namespace sdrint::services;

namespace {
// A stand-in ntfy server: collects the JSON bodies POSTed to it.
class FakeNtfy : public QTcpServer {
public:
    QList<QJsonObject> posts;
    FakeNtfy()
    {
        connect(this, &QTcpServer::newConnection, this, [this] {
            QTcpSocket* c = nextPendingConnection();
            auto* buf = new QByteArray;
            connect(c, &QTcpSocket::readyRead, c, [this, c, buf] {
                buf->append(c->readAll());
                const int end = int(buf->indexOf("\r\n\r\n"));
                if (end < 0)
                    return;
                const QByteArray head = buf->left(end).toLower();
                const int k = int(head.indexOf("content-length:"));
                const int len = k < 0 ? 0 : head.mid(k + 15, head.indexOf("\r\n", k) - k - 15).trimmed().toInt();
                if (buf->size() < end + 4 + len)
                    return;
                posts << QJsonDocument::fromJson(buf->mid(end + 4, len)).object();
                c->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 2\r\nConnection: close\r\n\r\n{}");
                c->disconnectFromHost();
                delete buf;
            });
        });
        listen(QHostAddress::LocalHost);
    }
};
} // namespace

class TestNotifier : public QObject {
    Q_OBJECT
private slots:
    void topics()
    {
        QVERIFY(isValidNtfyTopic("sdrinttest1234"));
        QVERIFY(isValidNtfyTopic("my_alerts-2"));
        QVERIFY(!isValidNtfyTopic(""));
        QVERIFY(!isValidNtfyTopic("has space"));
        QVERIFY(!isValidNtfyTopic("a/b"));
        QVERIFY(!isValidNtfyTopic(QString(65, QLatin1Char('x'))));
    }
    void servers()
    {
        QVERIFY(isValidNtfyServer("https://ntfy.sh"));
        QVERIFY(isValidNtfyServer("http://192.168.1.5:8080"));
        QVERIFY(isValidNtfyServer("https://example.org/ntfy"));
        QVERIFY(!isValidNtfyServer("https://ntfy.sh/"));
        QVERIFY(!isValidNtfyServer("ftp://ntfy.sh"));
        QVERIFY(!isValidNtfyServer("ntfy.sh"));
        QVERIFY(!isValidNtfyServer("https://user:pw@ntfy.sh"));
        QVERIFY(!isValidNtfyServer("https://ntfy.sh?x=1"));
    }

    // a military aircraft with a callsign goes out at once, civil ones never
    void militaryAircraftAlert()
    {
        QTemporaryDir dir;
        AppPaths::setOverrideDir(dir.path());
        registerMetaTypes();
        FakeNtfy ntfy;
        {
            EngineOptions eo;
            eo.simulate = true;
            Engine engine(eo);
            engine.settings.ntfyEnabled = true;
            engine.settings.ntfyServer = QStringLiteral("http://127.0.0.1:%1").arg(ntfy.serverPort());
            engine.settings.ntfyTopic = QStringLiteral("test-topic");
            Notifier n(&engine);
            auto plane = [&](const char* icao, const char* call, bool military) {
                Event e;
                e.tsMs = nowUtcMs();
                e.source = kSourceAdsb;
                e.sourceId = QString::fromLatin1(icao);
                e.name = QString::fromLatin1(call);
                e.payload[QStringLiteral("military")] = military;
                emit engine.eventDecoded(e);
            };
            plane("A12345", "UAL123", false);
            QTest::qWait(300);
            QCOMPARE(ntfy.posts.size(), 0);
            plane("AE1234", "RCH871", true);
            QTRY_COMPARE_WITH_TIMEOUT(ntfy.posts.size(), 1, 5000);
            QCOMPARE(ntfy.posts[0].value("topic").toString(), QStringLiteral("test-topic"));
            QVERIFY2(ntfy.posts[0].value("message").toString().contains(QStringLiteral("RCH871")),
                     qPrintable(ntfy.posts[0].value("message").toString()));
            engine.shutdown();   // saves settings: still inside the temporary folder
        }
        AppPaths::setOverrideDir({});
    }
};

QTEST_GUILESS_MAIN(TestNotifier)
#include "test_notifier.moc"
