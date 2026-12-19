// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "lora/lora_codec.h"
#include "lora/lora_rx.h"
#include "sim/lora_synth.h"

#include <QtTest>

using namespace sdrint;
using namespace sdrint::lora;
using sdrint::dsp::cf;

namespace {
QByteArray testPayload(int len, int seed)
{
    QByteArray b;
    sim::Rng rng(uint64_t(seed) + 1);
    for (int i = 0; i < len; ++i)
        b.append(char(rng.next() & 0xFF));
    return b;
}

struct RfCase {
    int sf = 11;
    double bw = 250000;
    double fs = 1000000;
    double offset = 250000;    // hardware centre above the channel
    double ppm = 0;
    float amp = 0.3f;
    float noise = 0.02f;
    int len = 32;
    int syncTx = 0x2B;
};

QList<LoraPacket> runRf(const RfCase& c, const QByteArray& payload)
{
    LoraParams lp;
    lp.sf = c.sf;
    lp.cr = 1;
    lp.crc = true;
    lp.ldro = autoLdro(c.sf, c.bw);
    sim::LoraSynthParams sp;
    sp.sf = c.sf;
    sp.bandwidth = c.bw;
    sp.sampleRate = c.fs;
    sp.clockErrorPpm = c.ppm;
    sp.extraOffsetHz = -c.offset;   // the channel sits below the hardware centre
    sp.syncWord = c.syncTx;
    sp.amplitude = c.amp;
    const std::vector<cf> frame = sim::loraFrameIq(encodeFrame(payload, lp), sp);
    const size_t lead = size_t(c.fs * 0.0137);   // arbitrary, non-aligned
    std::vector<cf> x(lead + frame.size() + size_t(c.fs * 0.05));
    std::copy(frame.begin(), frame.end(), x.begin() + long(lead));
    sim::Rng rng(77);
    sim::addNoise(x.data(), x.size(), c.noise, rng);
    std::vector<uint8_t> u8(x.size() * 2);
    sim::toU8(x.data(), x.size(), u8.data());

    LoraRxConfig rc;
    rc.inputRate = c.fs;
    rc.bandwidth = c.bw;
    rc.sf = c.sf;
    rc.offsetHz = c.offset;
    LoraReceiver rx(rc);
    QList<LoraPacket> got;
    rx.setCallback([&](const LoraPacket& p) { got << p; });
    for (size_t pos = 0; pos < u8.size(); pos += 2 * 40000)
        rx.processU8(u8.data() + pos, std::min<size_t>(2 * 40000, u8.size() - pos));
    return got;
}
} // namespace

class TestLora : public QObject {
    Q_OBJECT
private slots:
    void whiteningSequence()
    {
        const uint8_t expect[] = {0xFF, 0xFE, 0xFC, 0xF8, 0xF0, 0xE1, 0xC2, 0x85,
                                  0x0B, 0x17, 0x2F, 0x5E, 0xBC, 0x78, 0xF1, 0xE3};
        for (int i = 0; i < 16; ++i)
            QCOMPARE(whiteningByte(i), expect[i]);
    }

    void grayAndHamming()
    {
        for (int x = 0; x < 4096; ++x)
            QCOMPARE(grayDecode(grayEncode(x)), x);
        for (int cr = 1; cr <= 4; ++cr)
            for (int nib = 0; nib < 16; ++nib) {
                const uint8_t cw = hammingEncode(uint8_t(nib), cr);
                QCOMPARE(int(hammingDecode(cw, cr, nullptr)), nib);
                if (cr >= 3) {   // single data-bit errors are corrected
                    for (int bit = 0; bit < 4; ++bit) {
                        const int len = 4 + cr;
                        bool fixed = false;
                        const uint8_t bad = uint8_t(cw ^ (1 << (len - 1 - bit)));
                        QCOMPARE(int(hammingDecode(bad, cr, &fixed)), nib);
                        QVERIFY(fixed);
                    }
                }
            }
    }

    void codecRoundTrip()
    {
        for (int sf = 7; sf <= 12; ++sf)
            for (int cr = 1; cr <= 4; ++cr)
                for (bool ldro : {false, true})
                    for (int len : {1, 5, 16, 37, 64}) {
                        LoraParams p;
                        p.sf = sf;
                        p.cr = cr;
                        p.ldro = ldro;
                        const QByteArray payload = testPayload(len, sf * 100 + cr * 10 + len);
                        const std::vector<int> ids = encodeFrame(payload, p);
                        for (int id : ids)
                            QVERIFY(id >= 0 && id < (1 << sf));
                        QCOMPARE(int(ids.size()) - 8, payloadSymbolCount(decodeHeader(ids, sf, nullptr), p));
                        const auto f = decodeFrame(ids, p);
                        QVERIFY2(f.has_value(), qPrintable(QStringLiteral("sf %1 cr %2 len %3").arg(sf).arg(cr).arg(len)));
                        QCOMPARE(f->header.length, len);
                        QCOMPARE(f->header.cr, cr);
                        QVERIFY(f->crcOk);
                        QCOMPARE(f->payload, payload);
                    }
        // a corrupted payload byte fails the CRC
        LoraParams p;
        std::vector<int> ids = encodeFrame(testPayload(20, 1), p);
        ids[20] = (ids[20] + 300) % (1 << p.sf);
        const auto f = decodeFrame(ids, p);
        QVERIFY(!f || !f->crcOk);
    }

    void receiveRf_data()
    {
        QTest::addColumn<int>("sf");
        QTest::addColumn<double>("bw");
        QTest::addColumn<double>("ppm");
        QTest::addColumn<float>("noise");
        QTest::newRow("LongFast SF11/250k") << 11 << 250000.0 << 0.0 << 0.02f;
        QTest::newRow("LongFast +15 ppm crystal") << 11 << 250000.0 << 15.0 << 0.02f;
        QTest::newRow("LongFast -20 ppm noisy") << 11 << 250000.0 << -20.0 << 0.15f;
        QTest::newRow("ShortFast SF7/250k") << 7 << 250000.0 << 8.0 << 0.02f;
        QTest::newRow("MediumFast SF9/250k") << 9 << 250000.0 << -10.0 << 0.05f;
        QTest::newRow("LongSlow SF12/125k LDRO") << 12 << 125000.0 << 5.0 << 0.05f;
    }
    void receiveRf()
    {
        QFETCH(int, sf);
        QFETCH(double, bw);
        QFETCH(double, ppm);
        QFETCH(float, noise);
        RfCase c;
        c.sf = sf;
        c.bw = bw;
        c.ppm = ppm;
        c.noise = noise;
        const QByteArray payload = testPayload(40, sf);
        const QList<LoraPacket> got = runRf(c, payload);
        QCOMPARE(got.size(), 1);
        QCOMPARE(got.first().frame.payload, payload);
        QVERIFY(got.first().frame.crcOk);
        const double expectCfo = 906.875e6 * ppm * 1e-6;
        QVERIFY2(qAbs(got.first().cfoHz - expectCfo) < 400,
                 qPrintable(QStringLiteral("cfo %1 expected %2").arg(got.first().cfoHz).arg(expectCfo)));
        QVERIFY(got.first().snrDb > 0);
    }

    void otherSyncWordIgnoredAndNoise()
    {
        RfCase c;
        c.syncTx = 0x34;   // LoRaWAN public network, not Meshtastic
        QCOMPARE(runRf(c, testPayload(20, 3)).size(), 0);

        LoraRxConfig rc;
        LoraReceiver rx(rc);
        int n = 0;
        rx.setCallback([&](const LoraPacket&) { ++n; });
        std::vector<cf> x(1000000);
        sim::Rng rng(9);
        sim::addNoise(x.data(), x.size(), 0.05f, rng);
        rx.processComplex(x.data(), x.size());
        QCOMPARE(n, 0);
    }
};

QTEST_GUILESS_MAIN(TestLora)
#include "test_lora.moc"
