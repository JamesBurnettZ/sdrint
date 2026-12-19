// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "collectors/mesh_collector.h"
#include "core/settings.h"
#include "lora/lora_codec.h"
#include "lora/meshtastic.h"
#include "lora/meshtastic_crypto.h"
#include "lora/meshtastic_proto.h"
#include "sim/lora_synth.h"

#include <QtTest>

using namespace sdrint;
using namespace sdrint::lora;

class TestMeshCrypto : public QObject {
    Q_OBJECT
private slots:
    void aesKnownAnswers()
    {
        // FIPS-197 appendix C
        const QByteArray pt = QByteArray::fromHex("00112233445566778899aabbccddeeff");
        QCOMPARE(aesEncryptBlocks(QByteArray::fromHex("000102030405060708090a0b0c0d0e0f"), pt).toHex(),
                 QByteArray("69c4e0d86a7b0430d8cdb78070b4c55a"));
        QCOMPARE(aesEncryptBlocks(QByteArray::fromHex("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f"), pt)
                     .toHex(),
                 QByteArray("8ea2b7ca516745bfeafc49904b496089"));
        QVERIFY(aesEncryptBlocks(QByteArray(15, 'k'), pt).isEmpty());   // bad key length
    }

    void ctrNonceLayout()
    {
        // first keystream block = AES(packetId u64 LE | fromNode u32 LE | counter 0)
        const QByteArray key = meshDefaultKey();
        const quint32 from = 0xa1b2c3d4, id = 0x11223344;
        const QByteArray nonce = QByteArray::fromHex("44332211" "00000000" "d4c3b2a1" "00000000");
        const QByteArray ks0 = aesEncryptBlocks(key, nonce);
        const QByteArray zeros(40, '\0');
        const QByteArray ks = meshCrypt(key, from, id, zeros);
        QCOMPARE(ks.size(), 40);
        QCOMPARE(ks.left(16), ks0);
        // the counter is the last 4 bytes, big-endian
        QByteArray nonce2 = nonce;
        nonce2[15] = 2;
        QCOMPARE(ks.mid(32, 8), aesEncryptBlocks(key, nonce2).left(8));
        // decrypt = encrypt
        const QByteArray msg = "hello mesh, this spans more than one block";
        QCOMPARE(meshCrypt(key, from, id, meshCrypt(key, from, id, msg)), msg);
        QVERIFY(meshCrypt(QByteArray(5, 'x'), from, id, msg).isEmpty());
    }

    void keysAndHashes()
    {
        QCOMPARE(meshExpandPsk(QByteArray(1, '\x01')), meshDefaultKey());
        QByteArray k2 = meshDefaultKey();
        k2[15] = char(uint8_t(k2[15]) + 1);
        QCOMPARE(meshExpandPsk(QByteArray(1, '\x02')), k2);
        QVERIFY(meshExpandPsk(QByteArray(1, '\x00')).isEmpty());   // no encryption
        QCOMPARE(meshExpandPsk(QByteArray(20, 'a')).size(), 32);
        QCOMPARE(*meshParsePskText(QStringLiteral("AQ==")), QByteArray(1, '\x01'));
        QCOMPARE(meshParsePskText(QStringLiteral("U0RSSW50U2ltRmFtaWx5IQ=="))->size(), 16);
        QCOMPARE(meshParsePskText(QStringLiteral("000102030405060708090a0b0c0d0e0f"))->size(), 16);
        QVERIFY(!meshParsePskText(QStringLiteral("not a key")));
        QVERIFY(!meshParsePskText(QStringLiteral("AAAA")));   // 3 bytes
        MeshChannelKey lf;
        lf.name = QStringLiteral("LongFast");
        lf.psk = QByteArray(1, '\x01');
        QCOMPARE(int(lf.hash()), 0x08);
        // the list: user channels first, then the public default for every preset
        const QList<MeshChannelKey> list = meshChannelList(true, {QStringLiteral("Family|U0RSSW50U2ltRmFtaWx5IQ=="),
                                                                  QStringLiteral("Broken|zzz")});
        QCOMPARE(list.first().name, QStringLiteral("Family"));
        QVERIFY(!list.first().builtin);
        QVERIFY(std::any_of(list.begin(), list.end(), [](const MeshChannelKey& k) { return k.name == QLatin1String("LongFast"); }));
        QVERIFY(std::none_of(list.begin(), list.end(), [](const MeshChannelKey& k) { return k.name == QLatin1String("Broken"); }));
        QCOMPARE(meshChannelList(false, {}).size(), 0);
    }

    void protoRoundTrips()
    {
        const auto pos = parseMeshPosition(encodeMeshPosition(38.8895, -77.0353, 120, 1795000000));
        QVERIFY(pos && pos->lat && pos->lon);
        QVERIFY(qAbs(*pos->lat - 38.8895) < 1e-7 && qAbs(*pos->lon + 77.0353) < 1e-7);
        QCOMPARE(*pos->altitudeM, 120);
        QCOMPARE(pos->time, 1795000000u);
        const auto user = parseMeshUser(encodeMeshUser(QStringLiteral("!a1b2c3d4"), QStringLiteral("Ridge Repeater"),
                                                       QStringLiteral("RDGE"), 7));
        QVERIFY(user);
        QCOMPARE(user->longName, QStringLiteral("Ridge Repeater"));
        QCOMPARE(user->shortName, QStringLiteral("RDGE"));
        QCOMPARE(meshHwModelName(user->hwModel), QStringLiteral("T-Echo"));
        const auto tel = parseMeshTelemetry(encodeMeshDeviceMetrics(87, 3.95, 3600));
        QVERIFY(tel && tel->batteryLevel && tel->voltage);
        QCOMPARE(*tel->batteryLevel, 87);
        QVERIFY(qAbs(*tel->voltage - 3.95) < 1e-4);
        const auto data = parseMeshData(encodeMeshData(PortText, "hi"));
        QVERIFY(data);
        QCOMPARE(data->portnum, int(PortText));
        QCOMPARE(data->payload, QByteArray("hi"));

        // a wrong key gives random bytes: the strict Data parser rejects almost all
        sim::Rng rng(42);
        int accepted = 0;
        for (int i = 0; i < 2000; ++i) {
            QByteArray junk;
            const int n = 10 + int(rng.next() % 60);
            for (int k = 0; k < n; ++k)
                junk.append(char(rng.next() & 0xFF));
            accepted += parseMeshData(junk).has_value() ? 1 : 0;
        }
        QVERIFY2(accepted < 20, qPrintable(QString::number(accepted)));
    }

    void channelLinks()
    {
        const QByteArray set = encodeMeshChannelSet({{QString(), QByteArray(1, '\x01')},
                                                     {QStringLiteral("Family"), *meshParsePskText(QStringLiteral("U0RSSW50U2ltRmFtaWx5IQ=="))}});
        QByteArray b64 = set.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
        const auto chans = parseMeshChannelUrl(QStringLiteral("https://meshtastic.org/e/#") + QString::fromLatin1(b64));
        QCOMPARE(chans.size(), 2);
        QVERIFY(chans[0].first.isEmpty());
        QCOMPARE(chans[0].second, QByteArray(1, '\x01'));
        QCOMPARE(chans[1].first, QStringLiteral("Family"));
        QCOMPARE(chans[1].second.size(), 16);
        QVERIFY(parseMeshChannelUrl(QStringLiteral("https://example.com/nothing")).isEmpty());
    }

    void decodeIntoEvents()
    {
        MeshChannelKey pub;
        pub.name = QStringLiteral("LongFast");
        pub.psk = QByteArray(1, '\x01');
        MeshChannelKey fam;
        fam.name = QStringLiteral("Family");
        fam.psk = *meshParsePskText(QStringLiteral("U0RSSW50U2ltRmFtaWx5IQ=="));
        QHash<quint32, QString> names;
        auto decode = [&](const QByteArray& pkt, const QList<MeshChannelKey>& keys) {
            const auto h = parseMeshHeader(pkt);
            Event e = meshEvent(*h, MeshRadioInfo{}, 1000);
            const int port = meshDecodeInto(e, *h, pkt.mid(16), keys, &names);
            return std::make_pair(port, e);
        };
        const quint32 node = 0xa1c4e7d2;
        // node info teaches the name; a later position carries it
        auto [p1, e1] = decode(sim::meshtasticPacket(node, 0xFFFFFFFF, 1, 3, 3, pub, PortNodeInfo,
                                                     encodeMeshUser(QStringLiteral("!a1c4e7d2"), QStringLiteral("Ridge Repeater"),
                                                                    QStringLiteral("RDGE"), 7)),
                               {pub});
        QCOMPARE(p1, int(PortNodeInfo));
        QCOMPARE(e1.payload.value(QStringLiteral("long_name")).toString(), QStringLiteral("Ridge Repeater"));
        auto [p2, e2] = decode(sim::meshtasticPacket(node, 0xFFFFFFFF, 2, 3, 3, pub, PortPosition,
                                                     encodeMeshPosition(38.95, -77.10, 150, 0)),
                               {pub});
        QCOMPARE(p2, int(PortPosition));
        QVERIFY(e2.hasPosition());
        QVERIFY(qAbs(*e2.lat - 38.95) < 1e-6 && qAbs(*e2.lon + 77.10) < 1e-6);
        QCOMPARE(e2.name, QStringLiteral("Ridge Repeater"));
        QVERIFY(e2.summary.startsWith(QStringLiteral("Ridge Repeater: position")));
        QVERIFY(!e2.summary.contains(QStringLiteral("encrypted")));

        // a private channel: encrypted without its key, readable with it
        const QByteArray priv = sim::meshtasticPacket(0xd6e15c03, 0xFFFFFFFF, 3, 1, 3, fam, PortText, "dinner at 6");
        auto [p3, e3] = decode(priv, {pub});
        QCOMPARE(p3, 0);
        QVERIFY(!e3.payload.contains(QStringLiteral("text")));
        QVERIFY(e3.summary.contains(QStringLiteral("encrypted")));
        auto [p4, e4] = decode(priv, {fam, pub});
        QCOMPARE(p4, int(PortText));
        QCOMPARE(e4.payload.value(QStringLiteral("text")).toString(), QStringLiteral("dinner at 6"));
        QCOMPARE(e4.payload.value(QStringLiteral("channel")).toString(), QStringLiteral("Family"));
    }

    void overTheAir()
    {
        // an encrypted position sent over (simulated) RF ends up with a position
        MeshChannelKey pub;
        pub.name = QStringLiteral("LongFast");
        pub.psk = QByteArray(1, '\x01');
        const QByteArray pkt = sim::meshtasticPacket(0x3f02b9a8, 0xFFFFFFFF, 77, 2, 3, pub, PortPosition,
                                                     encodeMeshPosition(38.70, -77.30, 90, 0));
        LoraParams lp;   // LongFast
        sim::LoraSynthParams sp;
        sp.extraOffsetHz = -MeshCollector::kOffsetHz;
        sp.clockErrorPpm = 7;
        const std::vector<dsp::cf> iq = sim::loraFrameIq(encodeFrame(pkt, lp), sp);
        std::vector<dsp::cf> x(20000 + iq.size() + 50000);
        std::copy(iq.begin(), iq.end(), x.begin() + 20000);
        sim::Rng rng(3);
        sim::addNoise(x.data(), x.size(), 0.03f, rng);
        MeshCollector c;
        c.setChannels(meshChannelList(true, {}));
        QList<Event> got;
        connect(&c, &Collector::eventDecoded, this, [&](const Event& e) { got << e; });
        c.startOffline(1e6, MeshCollector::kOffsetHz, 0);
        c.processComplex(x.data(), x.size());
        QCOMPARE(got.size(), 1);
        QVERIFY(got[0].hasPosition());
        QVERIFY(qAbs(*got[0].lat - 38.70) < 1e-6);
        QCOMPARE(got[0].payload.value(QStringLiteral("port")).toString(), QStringLiteral("position"));
        QCOMPARE(c.decodedPackets(), quint64(1));
    }

    void keysStoredEncrypted()
    {
        QTemporaryDir dir;
        QSettings st(dir.filePath(QStringLiteral("s.ini")), QSettings::IniFormat);
        AppSettings a;
        a.meshChannels = {QStringLiteral("Family|U0RSSW50U2ltRmFtaWx5IQ==")};
        a.meshDecodePublic = false;
        a.save(st);
        st.sync();
        QFile f(dir.filePath(QStringLiteral("s.ini")));
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QByteArray raw = f.readAll();
        QVERIFY(!raw.contains("U0RSSW50U2ltRmFtaWx5IQ"));   // the key is not readable in the file
        QVERIFY(raw.contains("Family"));
        AppSettings b;
        b.load(st);
        QCOMPARE(b.meshChannels, a.meshChannels);
        QVERIFY(!b.meshDecodePublic);
    }
};

QTEST_GUILESS_MAIN(TestMeshCrypto)
#include "test_meshcrypto.moc"
