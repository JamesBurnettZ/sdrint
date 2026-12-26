// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// The LoRa tab's receiver: 2 MHz of the band, packets of any setting found
// and read by their sync word.
#include "collectors/lora_collector.h"
#include "lora/lora_codec.h"
#include "lora/lorawan.h"
#include "lora/meshcore.h"
#include "lora/meshtastic.h"
#include "lora/meshtastic_crypto.h"
#include "lora/meshtastic_proto.h"
#include "sim/lora_synth.h"

#include <QtTest>
#include <random>

using namespace sdrint;
using cf = std::complex<float>;

namespace {
constexpr double kFs = LoraCollector::kRate;
constexpr double kCenter = 906.5e6;

struct Tx {
    double freq;
    int sf;
    double bw;
    int sync;
    QByteArray bytes;
    double atSec;
};

// noise of power 1 over the 2 MHz and the packets, each 15 dB above the
// noise in its own bandwidth
std::vector<cf> air(const QList<Tx>& txs, double seconds, unsigned seed)
{
    std::mt19937 g(seed);
    std::normal_distribution<float> d(0.f, float(std::sqrt(0.5)));
    std::vector<cf> x(size_t(seconds * kFs));
    for (cf& v : x)
        v = cf(d(g), d(g));
    for (const Tx& t : txs) {
        lora::LoraParams lp;
        lp.sf = t.sf;
        lp.cr = 1;
        lp.crc = true;
        lp.ldro = lora::autoLdro(t.sf, t.bw);
        sim::LoraSynthParams sp;
        sp.sf = t.sf;
        sp.bandwidth = t.bw;
        sp.sampleRate = kFs;
        sp.preamble = 16;
        sp.syncWord = t.sync;
        sp.carrierHz = t.freq;
        sp.extraOffsetHz = t.freq - kCenter;
        const std::vector<cf> s = sim::loraFrameIq(lora::encodeFrame(t.bytes, lp), sp);
        double p = 0;
        for (const cf& v : s)
            p += std::norm(v);
        p /= double(s.size());
        const float gain = float(std::sqrt(std::pow(10.0, 1.5) * t.bw / kFs / p));
        const size_t at = size_t(t.atSec * kFs);
        for (size_t i = 0; i < s.size() && at + i < x.size(); ++i)
            x[at + i] += gain * s[i];
    }
    return x;
}

QList<Event> run(LoraCollector& c, const std::vector<cf>& x)
{
    QList<Event> events;
    QObject::connect(&c, &Collector::eventDecoded, &c, [&](const Event& e) { events << e; });
    c.setSynchronous(true);
    c.setFrequencies({kCenter});
    c.startOffline(kFs, kCenter, 1'700'000'000'000);
    for (size_t i = 0; i < x.size(); i += 32768)
        c.processComplex(x.data() + i, std::min<size_t>(32768, x.size() - i));
    return events;
}

const Event* find(const QList<Event>& ev, const QString& id)
{
    for (const Event& e : ev)
        if (e.sourceId == id)
            return &e;
    return nullptr;
}

lora::MeshChannelKey publicKey()
{
    lora::MeshChannelKey k;
    k.name = QStringLiteral("LongFast");
    k.psk = QByteArray(1, '\x01');
    k.builtin = true;
    return k;
}

QByteArray lorawanUplink(quint32 addr, quint16 fcnt, int port, int bytes)
{
    QByteArray b;
    b.append(char(0x40));   // unconfirmed data up
    for (int i = 0; i < 4; ++i)
        b.append(char((addr >> (8 * i)) & 0xFF));
    b.append(char(0x80));   // ADR, no FOpts
    b.append(char(fcnt & 0xFF));
    b.append(char(fcnt >> 8));
    b.append(char(port));
    b.append(QByteArray(bytes, '\x5A'));
    b.append(QByteArray(4, '\x11'));   // MIC
    return b;
}
} // namespace

class TestLoraCollector : public QObject {
    Q_OBJECT
private slots:
    void lorawanFields()
    {
        const auto f = lora::parseLorawan(lorawanUplink(0x260B1234, 513, 2, 11));
        QVERIFY(f);
        QCOMPARE(f->type, lora::LorawanFrame::UnconfirmedUp);
        QCOMPARE(f->devAddr, quint32(0x260B1234));
        QCOMPARE(int(f->fcnt), 513);
        QCOMPARE(f->fport, 2);
        QCOMPARE(f->payloadLength, 11);
        QVERIFY(f->adr);
        QCOMPARE(lora::lorawanNetworkOf(f->devAddr), QStringLiteral("The Things Network"));

        QByteArray join(1, char(0x00));
        join.append(QByteArray::fromHex("0807060504030201"));   // JoinEUI, little-endian on air
        join.append(QByteArray::fromHex("EFCDAB8967452301"));   // DevEUI
        join.append(QByteArray::fromHex("3412"));
        join.append(QByteArray(4, '\0'));
        const auto j = lora::parseLorawan(join);
        QVERIFY(j);
        QCOMPARE(j->type, lora::LorawanFrame::JoinRequest);
        QCOMPARE(lora::euiText(j->joinEui), QStringLiteral("01-02-03-04-05-06-07-08"));
        QCOMPARE(lora::euiText(j->devEui), QStringLiteral("01-23-45-67-89-AB-CD-EF"));
        QCOMPARE(int(j->devNonce), 0x1234);

        QVERIFY(!lora::parseLorawan(QByteArray("hello world")));   // RFU bits set
        QVERIFY(!lora::parseLorawan(QByteArray(3, '\x40')));
    }

    // Three networks at once, at three settings, none of them told: each is
    // found and read.
    void readsWhatItFinds()
    {
        const quint32 node = 0xa1c4e7d2;
        const QByteArray mesh = sim::meshtasticPacket(node, 0xFFFFFFFF, 7, 3, 3, publicKey(), lora::PortText, "hello from the ridge");
        const QByteArray wan = lorawanUplink(0x260B1234, 42, 10, 8);
        const QByteArray plain("TEMP=21.5C HUM=40%");
        const QList<Tx> txs{{906.875e6, 11, 250e3, 0x2B, mesh, 0.30},
                            {905.9e6, 9, 125e3, 0x34, wan, 0.20},
                            {907.2e6, 7, 125e3, 0x12, plain, 0.50}};
        LoraCollector c;
        c.setChannels(lora::meshChannelList(true, {}));
        const QList<Event> ev = run(c, air(txs, 2.6, 1));

        const Event* m = find(ev, lora::meshNodeId(node));
        QVERIFY2(m, qPrintable(QStringLiteral("%1 events").arg(ev.size())));
        QCOMPARE(m->payload.value(QStringLiteral("text")).toString(), QStringLiteral("hello from the ridge"));
        QCOMPARE(m->payload.value(QStringLiteral("sync_word")).toString(), QStringLiteral("0x2B"));
        QCOMPARE(m->payload.value(QStringLiteral("sf")).toInt(), 11);

        const Event* w = find(ev, QStringLiteral("LoRaWAN 260B1234"));
        QVERIFY(w);
        QCOMPARE(w->payload.value(QStringLiteral("fcnt")).toInt(), 42);
        QCOMPARE(w->payload.value(QStringLiteral("fport")).toInt(), 10);
        QCOMPARE(w->payload.value(QStringLiteral("operator")).toString(), QStringLiteral("The Things Network"));

        const Event* u = nullptr;
        for (const Event& e : ev)
            if (e.summary.startsWith(QStringLiteral("Text:")))
                u = &e;
        QVERIFY(u);
        QVERIFY(u->summary.contains(QStringLiteral("TEMP=21.5C")));
        QCOMPARE(u->payload.value(QStringLiteral("sync_word")).toString(), QStringLiteral("0x12"));
        QCOMPARE(ev.size(), 3);   // each once
    }

    // A MeshCore node advert, on its default channel.
    void meshcoreAdvert()
    {
        const QByteArray key(32, '\x42');
        const QByteArray f = lora::meshcoreTestAdvert(key, 1763900000, 2, 38.88, -77.03, QStringLiteral("Hilltop RPT"));
        LoraCollector c;
        const QList<Event> ev = run(c, air({{906.3e6, 10, 250e3, 0x12, f, 0.25}}, 2.0, 2));
        QCOMPARE(ev.size(), 1);
        QCOMPARE(ev[0].name, QStringLiteral("Hilltop RPT"));
        QCOMPARE(ev[0].payload.value(QStringLiteral("network")).toString(), QStringLiteral("MeshCore"));
    }

    // One packet, one channel, however many searches see it.
    void oneChannelEach()
    {
        const QByteArray mesh = sim::meshtasticPacket(0x11223344, 0xFFFFFFFF, 9, 3, 3, publicKey(), lora::PortText, "one");
        LoraCollector c;
        QList<radio::LoraDetection> heard;
        connect(&c, &LoraCollector::channelHeard, this, [&](const radio::LoraDetection& d) { heard << d; });
        c.setChannels(lora::meshChannelList(true, {}));
        const QList<Event> ev = run(c, air({{906.875e6, 11, 250e3, 0x2B, mesh, 0.2}, {906.875e6, 11, 250e3, 0x2B, mesh, 1.6}}, 2.8, 4));
        QCOMPARE(c.activeChannels(), 1);
        QCOMPARE(heard.size(), 2);   // two transmissions
        QCOMPARE(ev.size(), 2);
    }

    // Noise alone: nothing.
    void quiet()
    {
        LoraCollector c;
        QVERIFY(run(c, air({}, 2.0, 3)).isEmpty());
        QCOMPARE(c.activeChannels(), 0);
    }
};

QTEST_GUILESS_MAIN(TestLoraCollector)
#include "test_lora_collector.moc"
