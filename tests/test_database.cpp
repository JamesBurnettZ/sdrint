// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "core/database.h"
#include "core/export.h"

#include <QBuffer>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

using namespace sdrint;

class TestDatabase : public QObject {
    Q_OBJECT

    static Event makeEvent(const QString& src, const QString& id, qint64 ts, bool pos,
                           const QString& summary = QStringLiteral("hello"))
    {
        Event e;
        e.tsMs = ts;
        e.source = src;
        e.sourceId = id;
        e.name = id;
        if (pos) {
            e.lat = 38.5;
            e.lon = -77.25;
        }
        e.altitudeM = 100.0;
        e.freqMhz = src == kSourceAprs ? 144.39 : 1090.0;
        e.summary = summary;
        e.payload.insert(QStringLiteral("raw"), QStringLiteral("x,y\"z"));
        return e;
    }

private slots:
    void initTestCase() { registerMetaTypes(); }

    void schemaAndWal()
    {
        QTemporaryDir dir;
        Database db(QStringLiteral("t1"));
        QString err;
        QVERIFY2(db.open(dir.filePath(QStringLiteral("a.sqlite")), &err), qPrintable(err));
        QCOMPARE(db.journalMode().toLower(), QStringLiteral("wal"));
        QCOMPARE(db.totalEvents(), 0);
    }

    void insertAndQuery()
    {
        QTemporaryDir dir;
        Database db(QStringLiteral("t2"));
        QVERIFY(db.open(dir.filePath(QStringLiteral("b.sqlite"))));
        const qint64 now = nowUtcMs();
        QList<Event> evs{
            makeEvent(kSourceAprs, QStringLiteral("N0CALL-9"), now - 1000, true, QStringLiteral("pos")),
            makeEvent(kSourceAprs, QStringLiteral("N0CALL-9"), now - 500, false, QStringLiteral("status 100%")),
            makeEvent(kSourceAdsb, QStringLiteral("A1B2C3"), now - 2 * 3600 * 1000, true, QStringLiteral("UAL12")),
        };
        QVERIFY(db.insertEvents(evs));
        QVERIFY(evs[0].id > 0 && evs[1].id > evs[0].id);
        QCOMPARE(db.totalEvents(), 3);
        QCOMPARE(db.eventsSince(now - 60000), 2);

        EventFilter f;
        QCOMPARE(db.queryEvents(f, now).size(), 3);
        // newest first
        QCOMPARE(db.queryEvents(f, now).first().summary, QStringLiteral("status 100%"));
        f.sources = EventFilter::Adsb;
        QCOMPARE(db.queryEvents(f, now).size(), 1);
        f.sources = EventFilter::Both;
        f.windowMs = 3600 * 1000;
        QCOMPARE(db.queryEvents(f, now).size(), 2);
        f.windowMs = 0;
        f.onlyWithPosition = true;
        QCOMPARE(db.queryEvents(f, now).size(), 2);
        f.onlyWithPosition = false;
        f.text = QStringLiteral("100%");
        QCOMPARE(db.queryEvents(f, now).size(), 1);
        f.text = QStringLiteral("n0call");
        QCOMPARE(db.queryEvents(f, now).size(), 2);
        f.text = QStringLiteral("_");     // must be literal, not a wildcard
        QCOMPARE(db.queryEvents(f, now).size(), 0);
        f.text.clear();
        f.sinceMs = now - 800;            // Live Feed "Clear" pressed 0.8 s ago
        QCOMPARE(db.queryEvents(f, now).size(), 1);
        f.sinceMs = 0;

        // round-trip of nullable fields and the payload
        f = EventFilter{};
        const QList<Event> all = db.queryEvents(f, now);
        const Event& st = all.first();
        QVERIFY(!st.lat.has_value());
        QCOMPARE(st.payload.value(QStringLiteral("raw")).toString(), QStringLiteral("x,y\"z"));
        QVERIFY(qAbs(st.tsMs - (now - 500)) <= 1);

        // live-filter semantics match the SQL ones
        EventFilter lf;
        lf.text = QStringLiteral("ual");
        QVERIFY(lf.matches(evs[2], now));
        QVERIFY(!lf.matches(evs[0], now));
        // of one station, as it is also in the SQL
        lf = EventFilter{};
        lf.station = evs[2].sourceId;
        lf.stationSource = evs[2].source;
        QVERIFY(lf.matches(evs[2], now));
        QVERIFY(!lf.matches(evs[0], now));
        QCOMPARE(db.queryEvents(lf, now).size(), 1);
        lf.stationSource = QStringLiteral("mesh");
        QCOMPARE(db.queryEvents(lf, now).size(), 0);
    }

    void entityState()
    {
        QTemporaryDir dir;
        Database db(QStringLiteral("t3"));
        QVERIFY(db.open(dir.filePath(QStringLiteral("c.sqlite"))));
        const qint64 now = nowUtcMs();
        QList<Event> evs{
            makeEvent(kSourceAprs, QStringLiteral("K1ABC"), now - 5000, true),
            makeEvent(kSourceAprs, QStringLiteral("K1ABC"), now - 1000, false, QStringLiteral("msg")),
        };
        evs[1].payload.insert(QStringLiteral("type"), QStringLiteral("message"));
        QVERIFY(db.insertEvents(evs));
        auto s = db.entity(kSourceAprs, QStringLiteral("K1ABC"));
        QVERIFY(s.has_value());
        QCOMPARE(s->eventCount, 2);
        QVERIFY(s->lat.has_value());            // kept from the earlier event
        QCOMPARE(*s->lat, 38.5);
        QVERIFY(qAbs(s->firstSeenMs - (now - 5000)) <= 1);
        QVERIFY(qAbs(s->lastSeenMs - (now - 1000)) <= 1);
        QCOMPARE(s->lastSummary, QStringLiteral("msg"));
        QCOMPARE(db.queryEntities(0, now).size(), 1);
        QCOMPARE(db.queryEntities(500, now).size(), 0);
    }

    // Packets are all kept; only what has something to it makes a contact.
    void contactsOnlyWhenUseful()
    {
        QTemporaryDir dir;
        Database db(QStringLiteral("t9"));
        QVERIFY(db.open(dir.filePath(QStringLiteral("k.sqlite"))));
        const qint64 now = nowUtcMs();
        auto ev = [now](const QString& src, const QString& id, const QJsonObject& p, bool pos = false) {
            Event e = makeEvent(src, id, now, pos);
            e.name.clear();
            e.payload = p;
            return e;
        };
        QList<Event> evs{
            ev(kSourceMesh, QStringLiteral("!0000abcd"), {{QStringLiteral("encrypted_bytes"), 40}}),           // only encrypted
            ev(kSourceAprs, QStringLiteral("N0TLM"), {{QStringLiteral("type"), QStringLiteral("telemetry")}}),  // values without meaning
            ev(kSourceRadio, QStringLiteral("NXDN 460.1000"), {}),                                             // technical
            ev(kSourceAprs, QStringLiteral("N0WX"), {{QStringLiteral("type"), QStringLiteral("weather")}}),
            ev(kSourceMesh, QStringLiteral("!00001234"), {{QStringLiteral("decrypted"), true}, {QStringLiteral("text"), QStringLiteral("hi")}}),
            ev(kSourceVoice, QStringLiteral("462.5625 MHz"), {{QStringLiteral("kind"), QStringLiteral("voice")}}),
            ev(kSourceRadio, QStringLiteral("POCSAG 1234"), {{QStringLiteral("kind"), QStringLiteral("text")}}),
            ev(kSourceMesh, QStringLiteral("!0000beef"), {}, true),   // a position always counts
        };
        QVERIFY(db.insertEvents(evs));
        QStringList ids;
        for (const EntityState& e : db.queryEntities(0, now))
            ids << e.sourceId;
        ids.sort();
        QCOMPARE(ids, (QStringList{QStringLiteral("!00001234"), QStringLiteral("!0000beef"), QStringLiteral("462.5625 MHz"),
                                   QStringLiteral("N0WX"), QStringLiteral("POCSAG 1234")}));
        EventFilter all;
        QCOMPARE(db.queryEvents(all, now).size(), evs.size());   // the packets are all there
    }

    void workerThread()
    {
        QTemporaryDir dir;
        DatabaseService svc;
        QSignalSpy opened(&svc, &DatabaseService::opened);
        QSignalSpy stored(&svc, &DatabaseService::eventsStored);
        QSignalSpy results(&svc, &DatabaseService::eventsResult);
        svc.open(dir.filePath(QStringLiteral("d.sqlite")));
        QTRY_COMPARE(opened.size(), 1);
        QVERIFY(opened.first().at(0).toBool());
        for (int i = 0; i < 10; ++i)
            svc.submit(makeEvent(kSourceAdsb, QStringLiteral("ABC%1").arg(i), nowUtcMs(), true));
        QTRY_VERIFY(!stored.isEmpty());
        const int req = svc.requestEvents(EventFilter{});
        QTRY_COMPARE(results.size(), 1);
        QCOMPARE(results.first().at(0).toInt(), req);
        QCOMPARE(results.first().at(1).value<QList<Event>>().size(), 10);
        svc.stop();
    }

    void exportFormats()
    {
        QList<Event> evs{makeEvent(kSourceAprs, QStringLiteral("W1AW"), 1700000000000, true,
                                   QStringLiteral("a, \"quoted\" summary"))};
        QBuffer b;
        b.open(QIODevice::WriteOnly);
        QVERIFY(writeCsv(b, evs));
        const QList<QByteArray> lines = b.data().split('\n');
        QVERIFY(lines[0].startsWith("id,ts_utc,source"));
        QVERIFY(lines[1].contains("\"a, \"\"quoted\"\" summary\""));
        QVERIFY(lines[1].contains("2023-11-14T22:13:20.000Z"));

        QBuffer j;
        j.open(QIODevice::WriteOnly);
        QVERIFY(writeJsonLines(j, evs));
        const QJsonObject o = QJsonDocument::fromJson(j.data().trimmed()).object();
        QCOMPARE(o.value(QStringLiteral("source_id")).toString(), QStringLiteral("W1AW"));
        QCOMPARE(o.value(QStringLiteral("lat")).toDouble(), 38.5);
        QVERIFY(o.value(QStringLiteral("speed_kmh")).isNull());
    }
};

QTEST_GUILESS_MAIN(TestDatabase)
#include "test_database.moc"
