// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "decode/decoder.h"
#include "decode/meaning.h"
#include "decode/packet_kind.h"
#include "sim/signal_synth.h"

#include <QFile>
#include <QSignalSpy>
#include <QtTest>
#include <cmath>
#include <random>

using namespace sdrint;
using namespace sdrint::decode;

namespace {
struct Got {
    QStringList lines;
    Report report()
    {
        return [this](const QString& p, const QString& t) { lines << p + QStringLiteral("| ") + t; };
    }
    bool has(const char* s) const
    {
        return std::any_of(lines.begin(), lines.end(), [s](const QString& l) { return l.contains(QLatin1String(s)); });
    }
};

void addNoise(std::vector<float>& x, double sd)
{
    std::mt19937 g(7);
    std::normal_distribution<float> d(0, float(sd));
    for (float& v : x)
        v += d(g);
}

// continuous-phase tones, one per bit
std::vector<float> tones(const std::vector<int>& bits, double f0, double f1, double baud, double rate)
{
    std::vector<float> x;
    double ph = 0, t = 0;
    for (int b : bits) {
        for (; t < 1; t += baud / rate) {
            ph += 2 * M_PI * (b ? f1 : f0) / rate;
            x.push_back(float(std::sin(ph)));
        }
        t -= 1;
    }
    return x;
}

// FM at 64 kHz from a message in units of the deviation
TapPtr block(const std::vector<float>& m, size_t at, size_t n, double dev, double freq, double& ph)
{
    auto b = std::make_shared<TapBlock>();
    b->freqHz = freq;
    b->open = true;
    for (size_t i = at; i < at + n && i < m.size(); ++i) {
        ph += 2 * M_PI * dev * double(m[i]) / TapBlock::kNarrowRate;
        b->narrow.push_back(dsp::cf(float(0.2 * std::cos(ph)), float(0.2 * std::sin(ph))));
    }
    return b;
}
} // namespace

class TestDecode : public QObject {
    Q_OBJECT
private slots:
    void resampler()
    {
        Resampler r;
        r.configure(64000, 22050, 8000);
        std::vector<float> in(64000), out;
        for (size_t i = 0; i < in.size(); ++i)
            in[i] = float(std::sin(2 * M_PI * 1000 * double(i) / 64000));
        r.process(in.data(), in.size(), out);
        QVERIFY(qAbs(int(out.size()) - 22050) <= 2);
        // still a clean 1 kHz sine: fit and subtract it
        double a = 0, b = 0, e = 0, n = 0;
        for (size_t i = 1000; i < 20845; ++i) {
            const double w = 2 * M_PI * 1000 * double(i) / 22050;
            a += 2 * out[i] * std::sin(w);
            b += 2 * out[i] * std::cos(w);
            ++n;
        }
        a /= n;
        b /= n;
        QVERIFY(qAbs(std::hypot(a, b) - 1) < 0.02);
        for (size_t i = 1000; i < 20845; ++i) {
            const double w = 2 * M_PI * 1000 * double(i) / 22050;
            e += std::pow(out[i] - a * std::sin(w) - b * std::cos(w), 2) / n;
        }
        QVERIFY2(e < 1e-4, qPrintable(QString::number(e)));
    }

    void ais()
    {
        // a type 1 report from the AIVDM documentation
        const QByteArray arm = "15M67FC000G?ufbE`FepT@3n00Sa";
        QByteArray bits;
        for (char c : arm) {
            int v = c - 48;
            if (v > 40)
                v -= 8;
            for (int i = 5; i >= 0; --i)
                bits.append(char((v >> i) & 1));
        }
        QByteArray p(21, 0);
        for (int i = 0; i < 168; ++i)
            p[i / 8] = char(p[i / 8] | (bits[i] << (7 - i % 8)));
        const std::vector<uint8_t> line = aprs::hdlcEncode(aprs::appendFcs(p), 4, 2);
        for (double offset : {0.0, 0.3}) {   // and 700 Hz off frequency
            std::vector<float> x(2000, 0.f);
            double t = 0;
            for (uint8_t b : line) {
                for (; t < 1; t += 9600.0 / 64000)
                    x.push_back(float((b ? 1 : -1) + offset));
                t -= 1;
            }
            x.resize(x.size() + 2000);
            addNoise(x, 0.3);
            Got g;
            Ais a;
            a.configure(64000, g.report());
            a.process(x.data(), x.size());
            QCOMPARE(g.lines.size(), 1);
            QVERIFY2(g.has("MMSI 366053209") && g.has("37.80") && g.has("-122.34"), qPrintable(g.lines.join(u'\n')));
        }
    }

    void acars()
    {
        auto par = [](uint8_t c) { return uint8_t(c | ((__builtin_popcount(c) & 1) ? 0 : 0x80)); };
        QByteArray body;
        for (char c : QByteArray("2.N123AB\x15H11\x02M01AUA0123HELLO WORLD\x03"))
            body.append(char(par(uint8_t(c))));
        uint16_t crc = 0;
        for (char ch : body) {
            crc ^= uint8_t(ch);
            for (int i = 0; i < 8; ++i)
                crc = uint16_t((crc >> 1) ^ ((crc & 1) ? 0x8408 : 0));
        }
        QByteArray all(16, char(0xFF));
        all += QByteArray::fromHex("ab2a161601") + body;
        all.append(char(crc & 0xFF));
        all.append(char(crc >> 8));
        all.append(char(0x7F)).append(char(0xFF));
        std::vector<int> same;   // 1: no change (2400 Hz)
        int prev = 1;
        for (char ch : all)
            for (int i = 0; i < 8; ++i) {
                const int b = (uint8_t(ch) >> i) & 1;
                same.push_back(b == prev);
                prev = b;
            }
        std::vector<float> x = tones(same, 1200, 2400, 2400, 22050);
        addNoise(x, 0.2);
        Got g;
        Acars a;
        a.configure(22050, g.report());
        a.process(x.data(), x.size());
        QVERIFY2(g.has("aircraft N123AB") && g.has("label H1") && g.has("flight UA0123") && g.has("HELLO WORLD"), qPrintable(g.lines.join(u'\n')));
    }

    void mdc1200()
    {
        const uint8_t d[4] = {0x01, 0x80, 0x12, 0x34};
        QCOMPARE(int(Mdc1200::crc(d, 4)), 0x3E2E);
        uint8_t data[14] = {0x01, 0x80, 0x12, 0x34, 0x2E, 0x3E, 0};
        std::array<int, 112> il{};
        for (int i = 0, n = 0; i < 16; ++i)
            for (int j = 0; j < 7; ++j, ++n)
                il[size_t(j * 16 + i)] = (data[n / 8] >> (n % 8)) & 1;
        std::vector<int> bits(24, 0);
        for (int i = 39; i >= 0; --i)
            bits.push_back(int(0x07092A446Full >> i & 1));
        bits.insert(bits.end(), il.begin(), il.end());
        bits.resize(bits.size() + 8);
        std::vector<int> change;
        int prev = 0;
        for (int b : bits) {
            change.push_back(b != prev);
            prev = b;
        }
        std::vector<float> x = tones(change, 1200, 1800, 1200, 22050);
        addNoise(x, 0.2);
        Got g;
        Mdc1200 m;
        m.configure(22050, g.report());
        m.process(x.data(), x.size());
        QVERIFY2(g.has("unit 1234") && g.has("PTT ID"), qPrintable(g.lines.join(u'\n')));
    }

    // Frames as an independent encoder (OpenDMR's) sends them, with noise.
    void m17Message()
    {
        const QByteArray f = QByteArray::fromHex(
            "55f796b54298cadfac6baa16ced0f880c56d0ec85851850ffc66742bbdd89668cd76998dd483d0938613f398092c58c2"
            "75ffffe4574b54ebb4f60bac7e99880f51a743e85e8cab93cdbff43ae41cd90e970992a0602d6c5393289f01bc014d85"
            "75fff515684ae8949231eeea12826e820604cb5412df8483e341db0e7168d35bef7ad0c89a40922a4f5f86612c3aca21");
        // root raised cosine pulses, alpha 0.5, 10 samples per symbol; 600 Hz off frequency
        std::vector<float> x(size_t(f.size()) * 40 + 8000, 0.1f);
        for (int k = 0; k < f.size() * 4; ++k) {
            const int d = (uint8_t(f[k / 4]) >> (6 - 2 * (k % 4))) & 3;
            const double level = 0.4 * (d == 1 ? 1 : d == 0 ? 1 / 3. : d == 2 ? -1 / 3. : -1);
            for (int j = -40; j <= 40; ++j) {
                const double t = j / 10.0 + 1e-4;
                x[size_t(3000 + k * 10 + j)] += float(level * (std::sin(M_PI * t / 2) + 2 * t * std::cos(M_PI * t * 1.5)) / (M_PI * t * (1 - 4 * t * t)));
            }
        }
        addNoise(x, 0.1);
        Got g;
        M17Packet m;
        m.configure(g.report());
        m.process(x.data(), x.size());
        QCOMPARE(g.lines, QStringList{QStringLiteral("M17| VA3BPF to BG8AM · message: Hello from OpenDMR, this is a test message")});
    }

    void packetKinds_data()
    {
        QTest::addColumn<QString>("dest");
        QTest::addColumn<QByteArray>("rest");   // control, protocol, content
        QTest::addColumn<QString>("protocol");
        QTest::addColumn<QString>("type");
        const QByteArray ui("\x03\xF0");
        // heard on 144.39 MHz
        QTest::newRow("digipeater") << "BEACON" << ui + "!3809.92N/07918.85W#PHG5850/WIDE-RELAY digi on Elliott Knob,VA A=4440" << "APRS" << "Digipeater/gateway";
        QTest::newRow("weather") << "APMI06" << ui + "@282329z3850.35N/07730.22W_071/000g000t054r000p000P000h00b00000NVRC_WXStation" << "APRS" << "Weather";
        QTest::newRow("ultimeter") << "APRS" << ui + "$ULTW006D005601F64EB6----000086A00001----015403C50000005E" << "APRS" << "Weather";
        QTest::newRow("object") << "APMI03" << ui + ";145.510  *062133z3825.90N/07935.90WrVARA FM DIGI" << "APRS" << "Object";
        QTest::newRow("status") << "APOT2A" << ui + ">W4IY YORK DRIVE" << "APRS" << "Status";
        QTest::newRow("mic-e") << "SXSP4T" << ui + "'jJ#l ../]Power 25 watts" << "APRS" << "Position (Mic-E)";
        QTest::newRow("message") << "APRS" << ui + ":N0CALL   :hello{1" << "APRS" << "Message";
        QTest::newRow("beacon") << "BEACON" << ui + "Club meeting tonight" << "Packet" << "beacon";
        QTest::newRow("beacon, not status") << "BEACON" << ui + ">> Welcome to our node" << "Packet" << "beacon";
        QTest::newRow("mail") << "MAIL" << ui + "Mail for: W1AW" << "BBS" << "mail waiting";
        QTest::newRow("winlink") << "W1AW" << QByteArray("\x00\xF0", 2) + "[WL2K-5.0-B2FWIHJM$]" << "Winlink" << "session text";
        QTest::newRow("bbs") << "W1AW" << QByteArray("\x00\xF0", 2) + "[FBB-7.0-AB1FHMRX$]" << "BBS" << "session text";
        QTest::newRow("connect") << "W1AW" << QByteArray("\x3F") << "Packet" << "connect request";
        QTest::newRow("ready") << "W1AW" << QByteArray("\x31") << "Packet" << "received OK";
        QTest::newRow("netrom") << "NODES" << QByteArray("\x03\xCF\xFFSTNTON") + QByteArray(42, 'x') << "NET/ROM" << "Routing broadcast";
        QTest::newRow("ip") << "W1AW" << QByteArray("\x03\xCC") + QByteArray::fromHex("4500001c00000000401100002c0000012c000002003500350008") << "TCP/IP" << "UDP";
        QTest::newRow("ip, cut short") << "W1AW" << QByteArray("\x03\xCC\x4F") << "TCP/IP" << "compressed";
    }
    void packetKinds()
    {
        QFETCH(QString, dest);
        QFETCH(QByteArray, rest);
        QFETCH(QString, protocol);
        QFETCH(QString, type);
        const QByteArray raw = aprs::buildAx25Ui(QStringLiteral("K4EME-3"), dest, {}, {}).chopped(2) + rest;
        const auto f = aprs::parseAx25(raw);
        QVERIFY(f);
        const PacketKind k = packetKind(*f, 1, 144.39);
        QCOMPARE(k.protocol, protocol);
        QCOMPARE(k.type, type);
        QCOMPARE(k.event.has_value(), protocol == QLatin1String("APRS"));
        QVERIFY(type != QLatin1String("Digipeater/gateway") || k.event->hasPosition());

        // and through the receiver: FM at 64 kHz
        std::vector<float> x(32000, 0.f);
        const auto a = sim::aprsFrameAudio(raw, TapBlock::kNarrowRate, 1.0);
        x.insert(x.end(), a.begin(), a.end());
        x.resize(x.size() + 32000);
        Dsp d;
        QSignalSpy spy(&d, &Dsp::packet);
        double ph = 0;
        for (size_t i = 0; i < x.size(); i += 1280)
            d.process(block(x, i, 1280, 3000, 144.39e6, ph));
        QCOMPARE(spy.size(), 1);
        QCOMPARE(spy[0][1].toByteArray(), raw);
    }

    void radioPositions()
    {
        RadioGps g;
        const auto report = [&](const char* lat, qint64 ms) {
            std::optional<Event> e;
            for (const QString& l : {QStringLiteral("SRC(MNIS): 00011019;"),
                                     QStringLiteral("DST(MNIS): 00000801; MNIS LRRP;"), QStringLiteral("Time: 2026.12.06 21:10:21"),
                                     QStringLiteral("Lat: %1 Lon: -79.06377 (%1, -79.06377)").arg(QLatin1String(lat)),
                                     QStringLiteral("Radius: 9579m"), QStringLiteral("Speed: 10.0000 m/s 36.0000 km/h 22.3690 mph")})
                if (auto x = g.line(l, QStringLiteral("DMR"), {}, ms))
                    e = x;
            if (auto x = g.line(QStringLiteral("Sync: +DMR   slot1  [slot2] | Color Code=05 | IDLE"), QStringLiteral("DMR"), {}, ms))
                e = x;
            return e;
        };
        const qint64 t0 = QDateTime::fromString(QStringLiteral("2026-12-06T21:21:15Z"), Qt::ISODate).toMSecsSinceEpoch();
        QVERIFY(!report("38.12957", t0));            // the first could be wrong
        QVERIFY(report("38.12940", t0 + 10000));
        QVERIFY(!report("35.31699", t0 + 30000));    // damaged
        const auto e = report("38.12957", t0 + 60000);
        QVERIFY(e);
        QCOMPARE(e->source, kSourceRadio);
        QCOMPARE(e->sourceId, QStringLiteral("DMR 11019"));
        QCOMPARE(*e->lat, 38.12957);
        QCOMPARE(*e->speedKmh, 36.0);
        QCOMPARE(e->payload[QStringLiteral("accuracy_m")].toDouble(), 95.79);
        QVERIFY2(e->summary.contains(QStringLiteral("position is 11 min old")), qPrintable(e->summary));
        // formats that do not name the sender
        const QString other = QStringLiteral("Lat: 40.0 Lon: -80.0 (40.00000, -80.00000)");
        QVERIFY(!g.line(other, QStringLiteral("NXDN48"), QStringLiteral("77"), t0));
        QVERIFY(!g.flush(t0));
        QVERIFY(!g.line(other, QStringLiteral("NXDN48"), QStringLiteral("77"), t0 + 9000));
        QVERIFY(g.flush(t0 + 9000));
    }

    // Harris radios: sender and position in one line; one for each
    // transmission, and the next may be on another frequency.
    void harrisPositions()
    {
        RadioGps g;
        const qint64 t0 = 1765000000000;
        const QString p1 = QStringLiteral("SRC: 00012345; GPS: 38.123456°, -79.123456°;");
        const QString p2 = QStringLiteral("LCH: 1; SRC: 00012345; GPS: 38.123400°, -79.123400°; Curr Fix; #Sats: 9; COG: 270.000000°; SPD: 48.500000 k/h; T: 12:00:01;");
        const QString proto = QStringLiteral("P25 Phase 2");
        QVERIFY(!g.line(p1, proto, QStringLiteral("99"), t0));
        QVERIFY(!g.flush(t0));   // the first could be wrong
        g.reset();
        QVERIFY(!g.line(p2, proto, QStringLiteral("99"), t0 + 20000));
        const auto e = g.flush(t0 + 20000);
        QVERIFY(e);
        QCOMPARE(e->sourceId, QStringLiteral("P25 Phase 2 12345"));
        QCOMPARE(*e->lat, 38.1234);
        QCOMPARE(*e->lon, -79.1234);
        QCOMPARE(*e->speedKmh, 48.5);
        QCOMPARE(*e->headingDeg, 270.0);
        // nobody to put on the map
        QVERIFY(!g.line(QStringLiteral("LCH: 0; SRC: UNK; GPS: 38.1°, -79.1°;"), proto, QStringLiteral("99"), t0));
        QVERIFY(!g.pending());
        QVERIFY(!g.line(QStringLiteral("LCH: 0; SRC: 00012345; GPS: Not Enabled / No Hardware Present;"), proto, {}, t0));
        QVERIFY(!g.pending());
    }

    void ctcssAndDcs()
    {
        QCOMPARE(dcsWord(023), 0x763813u);
        for (double f : {67.0, 100.0, 103.5, 250.3}) {
            std::vector<float> x(22050 * 4);
            for (size_t i = 0; i < x.size(); ++i)
                x[i] = float(0.12 * std::sin(2 * M_PI * f * double(i) / 22050) + 0.3 * std::sin(2 * M_PI * 900 * double(i) / 22050));
            addNoise(x, 0.1);
            Got g;
            Subtone s;
            s.configure(22050, g.report());
            s.process(x.data(), x.size());
            QVERIFY2(g.has(qPrintable(QStringLiteral("tone %1 Hz").arg(f, 0, 'f', 1))), qPrintable(g.lines.join(u'\n')));
        }
        std::vector<float> x;
        for (size_t i = 0; i < 22050 * 3; ++i) {
            const int bit = int(double(i) * 134.4 / 22050);
            x.push_back(((dcsWord(0265) >> (bit % 23)) & 1) ? 0.12f : -0.12f);
        }
        addNoise(x, 0.1);
        Got g;
        Subtone s;
        s.configure(22050, g.report());
        s.process(x.data(), x.size());
        QVERIFY2(g.has("code 265"), qPrintable(g.lines.join(u'\n')));
    }

    void rds()
    {
        std::vector<int> bits;
        auto blk = [&](uint16_t d, uint16_t off) {
            const uint32_t w = (uint32_t(d) << 10) | (Rds::checkword(d) ^ off);
            for (int i = 25; i >= 0; --i)
                bits.push_back(int(w >> i & 1));
        };
        const QByteArray ps = "ROCK 101", rt = "Now playing: a test song\r   ";
        for (int rep = 0; rep < 8; ++rep) {
            for (int i = 0; i < 4; ++i) {
                blk(0x54A8, 0x0FC);
                blk(uint16_t((5 << 5) | i), 0x198);
                blk(0xE0E0, 0x168);
                blk(uint16_t(uint8_t(ps[2 * i]) << 8 | uint8_t(ps[2 * i + 1])), 0x1B4);
            }
            for (int i = 0; i < 7; ++i) {
                blk(0x54A8, 0x0FC);
                blk(uint16_t((2 << 12) | (5 << 5) | i), 0x198);
                blk(uint16_t(uint8_t(rt[4 * i]) << 8 | uint8_t(rt[4 * i + 1])), 0x168);
                blk(uint16_t(uint8_t(rt[4 * i + 2]) << 8 | uint8_t(rt[4 * i + 3])), 0x1B4);
            }
        }
        std::vector<float> x;
        int level = 0;
        double t = 0;
        size_t n = 0;
        for (int b : bits) {
            level ^= b;
            for (; t < 1; t += 1187.5 / 256000, ++n)
                x.push_back(float(0.05 * (level ? 1 : -1) * std::sin(2 * M_PI * t) * std::cos(2 * M_PI * 57002.0 * double(n) / 256000 + 1)
                                  + 0.4 * std::sin(2 * M_PI * 1000 * double(n) / 256000) + 0.09 * std::sin(2 * M_PI * 19000 * double(n) / 256000)));
            t -= 1;
        }
        addNoise(x, 0.1);
        Got g;
        Rds r;
        r.configure(256000, g.report());
        r.process(x.data(), x.size());
        QVERIFY2(g.has("name: ROCK 101") && g.has("text: Now playing: a test song") && g.has("WAAA") && g.has("Rock"), qPrintable(g.lines.join(u'\n')));
    }

    void noiseIsQuiet()
    {
        std::vector<float> x(22050 * 30);
        addNoise(x, 0.5);
        Got g;
        Acars a;
        a.configure(22050, g.report());
        a.process(x.data(), x.size());
        Mdc1200 m;
        m.configure(22050, g.report());
        m.process(x.data(), x.size());
        M17Packet p;
        p.configure(g.report());
        p.process(x.data(), x.size());
        Subtone s;
        s.configure(22050, g.report());
        s.process(x.data(), x.size());
        Ais i;
        i.configure(64000, g.report());
        i.process(x.data(), x.size());
        Rds r;
        r.configure(256000, g.report());
        r.process(x.data(), x.size());
        QVERIFY2(g.lines.isEmpty(), qPrintable(g.lines.join(u'\n')));
        QCOMPARE(estimateBaud(std::vector<float>(x.begin(), x.begin() + 48000), 48000), 0);
    }

    void symbolRate_data()
    {
        QTest::addColumn<int>("rate");
        QTest::addColumn<int>("levels");
        QTest::addColumn<double>("rolloff");
        for (int levels : {2, 4})
            for (int rate : {1200, 2400, 4800, 6000, 9600})
                for (double a : {0.2, 0.5})
                    QTest::addRow("%d baud, %d levels, rolloff %.1f", rate, levels, a) << rate << levels << a;
    }
    // Random symbols, raised-cosine shaped, with some noise
    void symbolRate()
    {
        QFETCH(int, rate);
        QFETCH(int, levels);
        QFETCH(double, rolloff);
        std::mt19937 rng(7);
        std::normal_distribution<float> noise(0.f, 0.1f);
        const double sps = 48000.0 / rate;
        std::vector<float> x(48000);
        for (float& v : x)
            v = noise(rng);
        for (int k = 0; k < rate; ++k) {
            const double sym = double(2 * int(rng() % unsigned(levels)) - levels + 1) / (levels - 1);
            for (int i = std::max(0, int((k - 8) * sps)); i < std::min(48000, int((k + 8) * sps)); ++i) {
                const double t = i / sps - k;
                const double sinc = std::abs(t) < 1e-9 ? 1 : std::sin(M_PI * t) / (M_PI * t);
                const double q = 1 - 4 * rolloff * rolloff * t * t;
                const double shape = std::abs(q) < 1e-6 ? M_PI / 4 : std::cos(M_PI * rolloff * t) / q;
                x[size_t(i)] += float(sym * sinc * shape);
            }
        }
        QCOMPARE(estimateBaud(x, 48000), rate);
    }

    void p25Grants()
    {
        P25Trunk t;
        t.tune(460450000);
        const QString update = QStringLiteral("SVC [04] CHAN-T [8021] CHAN-R [8341] Group [65101][FE4D]");
        QVERIFY(t.line(update).isEmpty());   // where that is, is not known yet
        t.line(QStringLiteral("Channel Identifier [8] Channel Type [3] Transmit Offset [2000]"));
        t.line(QStringLiteral("Channel Spacing [064] Base Frequency [05667240] [453000000]"));
        t.line(QStringLiteral("Channel Identifier [0] BW [68] Transmit Offset [0900]"));
        t.line(QStringLiteral("Channel Spacing [064] Base Frequency [00000000] [453000000]"));
        QVERIFY(t.system().isEmpty());
        t.line(QStringLiteral("LRA [0A] WACN [924C9] SYSID [00A] NAC [B77]"));
        QCOMPARE(t.system(), QStringLiteral("924C900AB77"));

        auto g = t.line(update);   // TDMA
        QCOMPARE(g.size(), 1);
        QCOMPARE(g[0].freqHz, 453200000);
        QCOMPARE(g[0].slot, 2);
        QCOMPARE(g[0].target, 65101u);
        QVERIFY(!g[0].encrypted && !g[0].emergency);
        QCOMPARE(g[0].text(), QStringLiteral("Talkgroup 65101 · TDMA slot 2"));

        g = t.line(QStringLiteral("SVC [C4] CHAN [0254] Group [120] Source [5201078]"));   // FDMA
        QCOMPARE(g.size(), 1);
        QCOMPARE(g[0].freqHz, 460450000);
        QCOMPARE(g[0].slot, 0);
        QCOMPARE(g[0].text(), QStringLiteral("Talkgroup 120 · from radio 5201078 · FDMA · EMERGENCY · 🔒 encrypted"));

        QCOMPARE(t.line(QStringLiteral("Channel 1 [8020] Group 1 [7][0007]")).value(0).target, 7u);
        QVERIFY(t.line(QStringLiteral("Channel 1 [8020] Group 1 [7][0007] Encrypted")).value(0).encrypted);
        g = t.line(QStringLiteral("CHAN1 [0010] SG [7][0007] CHAN2 [0011] SG [8][0008]"));
        QCOMPARE(g.size(), 2);
        QCOMPARE(g[1].freqHz, 453212500);
        g = t.line(QStringLiteral("CHAN: 0248; SRC: 11; TGT: 22; "));
        QCOMPARE(g.size(), 1);
        QVERIFY(g[0].unit && g[0].source == 11 && g[0].target == 22);
        QCOMPARE(t.line(QStringLiteral("CHAN: 0248; Timer: 3.000000 Seconds; Target: 22;")).size(), 1);
        QCOMPARE(t.line(QStringLiteral("Group Voice Channel Update - Ch: 8020 TG: 5; Ch: 8021 TG: 6; ")).size(), 2);
        // not voice, not a channel, or damaged
        for (const char* l : {"DSO: 01; CHAN-T: 0248; CHAN-R: 03D8; Target: 5201078;", "SVC [04] CHAN-T [FFFF] CHAN-R [FFFF] Group [1][0001]",
                              "LRA [0A] SYSID [00A] RFSS ID [010] SITE ID [010] CHAN [0254] SSC [70]", "SVC [04] CHAN [0254] Group [120] Source [1] ERR"})
            QVERIFY2(t.line(QString::fromLatin1(l)).isEmpty(), l);

        t.tune(453200000);   // the voice channel belongs to the same site
        QCOMPARE(t.system(), QStringLiteral("924C900AB77"));
        QCOMPARE(t.line(update).size(), 1);
        t.tune(851000000);   // another system: its channel numbers are its own
        QVERIFY(t.line(update).isEmpty());
    }

    void voiceLines()
    {
        VoiceLine v = parseVoiceLine(QStringLiteral("Sync: +DMR   slot1  [SLOT2] | Color Code=04 | VC5 "));
        QVERIFY(v.good && !v.encrypted);
        QCOMPARE(v.protocol, QStringLiteral("DMR"));
        QCOMPARE(v.meta.value(0).second, QStringLiteral("04"));
        v = parseVoiceLine(QStringLiteral(" SLOT 2 TGT=19535 SRC=2222223 Group Call  "));
        QVERIFY(v.protocol.isEmpty() && !v.good);
        QCOMPARE(v.meta, (QList<QPair<QString, QString>>{{"To", "19535"}, {"From", "2222223"}}));
        // P25: 0x80 means clear, 0x84 is AES-256
        v = parseVoiceLine(QStringLiteral(" LDU2 ALG ID: 0x80 KEY ID: 0x0000 MI: 0x00"));
        QVERIFY(v.clear && !v.encrypted && v.meta.isEmpty());
        v = parseVoiceLine(QStringLiteral(" LDU2 ALG ID: 0x84 KEY ID: 0x1234 MI: 0xAB"));
        QVERIFY(v.encrypted);
        QVERIFY(v.meta.contains({QStringLiteral("Cipher"), QStringLiteral("AES-256")}) && v.meta.contains({QStringLiteral("Key ID"), QStringLiteral("1234")}));
        QVERIFY(parseVoiceLine(QStringLiteral(" SLOT 1 TGT=1 SRC=2 Group Encrypted Call")).encrypted);
        // frames that fail their check prove nothing (noise produces them)
        QVERIFY(!parseVoiceLine(QStringLiteral("Sync: +M17 STR LICH G24 ERR")).good);
        QVERIFY(!parseVoiceLine(QStringLiteral("Sync: +dPMR  dPMR Frame Sync 2 ")).good);
        QVERIFY(!parseVoiceLine(QStringLiteral(" TG=(CRC ERR) Src=(CRC ERR) Channel Code =(CRC ERR) Scrambler")).encrypted);
        QVERIFY(parseVoiceLine(QStringLiteral(" TG=0010011 Src=0000243 Channel Code=31")).good);
    }

    void controlChannels()
    {
        QVERIFY(channelMark(QStringLiteral("Sync: +P25p1  NAC: [2A1]  TSBK")) > 0);
        QVERIFY(channelMark(QStringLiteral(" C_ALOHA_SYS_PARMS: Tiny; Net ID: 1; Site ID: 2;")) > 0);
        QVERIFY(channelMark(QStringLiteral(" SLCO Connect Plus Control Channel - Net ID: 1 Site ID: 2")) > 0);
        QVERIFY(channelMark(QStringLiteral("Sync: +NXDN96  RCCH ")) > 0);
        QVERIFY(channelMark(QStringLiteral("Sync: -EDACS  ")) > 0);
        QVERIFY(channelMark(QStringLiteral("Sync: +P25p1  NAC: [2A1]  LDU1")) < 0);
        QVERIFY(channelMark(QStringLiteral("Sync: +NXDN96  RTCH ")) < 0);
        for (const char* l : {"Sync: +P25p1  NAC: [2A1]  TSBK ERR", " Secondary Control Channel Broadcast", "Sync:  EDACS A",
                              " SLCO Connect Plus Traffic Channel - Net ID: 1 Site ID: 2", "Sync: +DMR   slot1  [slot2] | Color Code=05 | IDLE"})
            QCOMPARE(channelMark(QString::fromLatin1(l)), 0);
        QVERIFY(isTrunkable(QStringLiteral("P25 Phase 1")) && !isTrunkable(QStringLiteral("M17")));
    }

    void meanings_data()
    {
        QTest::addColumn<QString>("protocol");
        QTest::addColumn<QString>("line");
        QTest::addColumn<QString>("kind");
        QTest::addColumn<QString>("plain");
        const auto row = [](const char* n, const char* p, const char* l, const char* k, const char* s = "") { QTest::newRow(n) << p << l << k << s; };
        row("frame", "DMR", "Sync: +DMR   slot1  [slot2] | Color Code=05 | IDLE", "");
        row("hex", "DMR", "Moto Data Channel: 29; 00 00 00 07 05 FC 00 00", "");
        row("lrrp", "DMR", "LRRP SRC: 11048; Response to TGT: 801;", "");
        row("binary", "DMR", "UTF8 Text: _-- -11002_____", "");
        row("binary 2", "DMR", "UTF8 Text: -_o.______", "");
        row("call", "DMR", "SLOT 2 TGT=19535 SRC=2222223 Group Call", "voice", "2222223 calling 19535");
        row("encrypted", "DMR", "SLOT 1 TGT=1 SRC=2 Group Encrypted Call", "voice", "2 calling 1 · encrypted");
        row("text", "DMR", "Text: Meet at the station", "text", "Meet at the station");
        row("p25 control", "P25 Phase 1", "LRA [0A] WACN [924C9] SYSID [00A] NAC [B77]", "");
        row("p25 patch", "P25 Phase 1", "SG: 65102; KEY: 0000; WGID: 8388729;  Patch Active; SSN: 02", "");
        row("p25 grant", "P25 Phase 1", "SVC [00] CHAN [0254] Group [801] Source [1234]", "", "");
        row("gps", "GPS", "DMR radio 11019 · 38.00000, -79.00000", "gps", "DMR radio 11019 · 38.00000, -79.00000");
        row("mdc", "MDC-1200", "unit 1233 · PTT ID (key-up) · raw 01801233914a00", "id", "unit 1233 · PTT ID (key-up)");
        row("page", "POCSAG1200", "Address: 1234  Function: 3  Alpha:   Call home", "text", "Page to 1234: Call home");
        row("tone page", "POCSAG1200", "Address: 1234  Function: 0", "");
        row("flex", "FLEX", "2026-12-06 10:00:00|1600/2/K/A|06.123|001234567|ALN|Hello there", "text", "Page to 1234567: Hello there");
        row("raw weather", "APRS", "Other · K4EME-15 · $ULTW0092005802314EB6", "weather", "Other · K4EME-15 · $ULTW0092005802314EB6");
        row("sensor", "Acurite-Tower", "id=12 temperature_C=21.5 mic=CHECKSUM", "weather", "Acurite-Tower: id=12 temperature_C=21.5");
    }
    void meanings()
    {
        QFETCH(QString, protocol);
        QFETCH(QString, line);
        QFETCH(QString, kind);
        QFETCH(QString, plain);
        const Meaning m = meaning(protocol, line);
        QCOMPARE(m.kind, kind);
        QCOMPARE(m.text, plain);
    }

    // Recordings (48 kHz discriminator, from the dsdcc project), through the
    // whole chain:
    //   WEBSDRINT_DECODE_SAMPLES=<dir> tests-bin/test_decode recordings
    // A weather sensor at 433.92 MHz, through the whole chain.
    void sensor()
    {
        // Nexus: on-off keying, 36 bits (ID 5A, battery good, channel 1, 21.5 C, 45 %) sent 12 times
        const double fs = TapBlock::kWideRate;
        std::vector<float> key(size_t(fs), 0.f);
        auto put = [&](int us, float v) { key.insert(key.end(), size_t(us * fs / 1e6), v); };
        for (int n = 0; n < 12; ++n) {
            for (int i = 35; i >= 0; --i) {
                put(500, 1);
                put((0x5A80D7F2DULL >> i) & 1 ? 2000 : 1000, 0);
            }
            put(500, 1);
            put(4000, 0);
        }
        key.insert(key.end(), size_t(fs), 0.f);
        Decoder d;
        d.start();
        QTest::qWait(500);
        uint32_t seed = 1;
        auto noise = [&seed] { return (float((seed = seed * 1664525u + 1013904223u) >> 16) / 32768.f - 1.f) * 0.01f; };
        for (size_t at = 0; at < key.size(); at += 5120) {
            auto b = std::make_shared<TapBlock>();
            b->freqHz = 433.92e6;
            for (size_t i = at; i < std::min(key.size(), at + 5120); ++i) {
                const double ph = 2 * M_PI * 20000 * double(i) / fs;   // sensors are off frequency
                b->wide.push_back(dsp::cf(0.2f * key[i] * float(std::cos(ph)) + noise(), 0.2f * key[i] * float(std::sin(ph)) + noise()));
            }
            d.feed(b);
            QTest::qWait(5);
        }
        QTRY_COMPARE_WITH_TIMEOUT(d.protocol(), QStringLiteral("Nexus-TH"), 5000);
        QVERIFY(d.verified());
        const QString said = QString::fromUtf8(QJsonDocument(d.log().last().toObject()).toJson());
        QVERIFY2(said.contains(QLatin1String("temperature_C=21.5")) && said.contains(QLatin1String("humidity=45")), qPrintable(said));
    }

    // Pages and 9600 baud packets through the whole chain, as radio samples.
    void dataSignals()
    {
        auto bch = [](uint32_t v) { return bchEncode(v); };
        std::vector<float> msg(32000, 0.f);
        double t = 0;
        auto put = [&](float v, double baud) {
            for (; t < 1; t += baud / 64000)
                msg.push_back(v);
            t -= 1;
        };
        for (int page = 0; page < 2; ++page) {
            for (int i = 0; i < 576; ++i)
                put(i % 2 ? 0.75f : -0.75f, 1200);
            std::vector<uint32_t> w(17, 0x7A89C197);
            w[0] = 0x7CD215D8;
            w[1] = bch(uint32_t(1000 + page) << 2);   // digits: 12345
            w[2] = bch(1u << 20 | 0b10000100110000101010);
            for (uint32_t v : w)
                for (int i = 31; i >= 0; --i)
                    put(v >> i & 1 ? -0.75f : 0.75f, 1200);
            msg.resize(msg.size() + 16000);
        }
        uint32_t reg = 0;
        for (uint8_t b : aprs::hdlcEncode(aprs::appendFcs(aprs::buildAx25Ui(QStringLiteral("N0CALL-9"), QStringLiteral("CQ"), {}, "fast packet")), 60, 4)) {
            const uint32_t s = b ^ (reg >> 11 & 1) ^ (reg >> 16 & 1);
            reg = reg << 1 | s;
            put(s ? 0.5f : -0.5f, 9600);
        }
        msg.resize(msg.size() + 32000);
        Decoder d;
        d.start();
        double ph = 0;
        for (size_t at = 0; at < msg.size(); at += 1280)
            d.feed(block(msg, at, 1280, 6000, 152e6, ph));
        auto said = [&] { return QString::fromUtf8(QJsonDocument(d.log()).toJson()); };
        QTRY_VERIFY_WITH_TIMEOUT(said().contains(QLatin1String("fast packet")), 10000);
        QVERIFY2(said().contains(QLatin1String("Page to 8000: 12345")) && said().contains(QLatin1String("Page to 8008: 12345")), qPrintable(said()));
    }

    void recordings_data()
    {
        QTest::addColumn<QString>("file");
        QTest::addColumn<QString>("protocol");
        QTest::newRow("dmr") << "dmr_it_8.dis" << "DMR";
        QTest::newRow("ysf") << "ysf_f5zoo.dis" << "Yaesu System Fusion";
        QTest::newRow("dstar") << "dstar_f1zil_1.dis" << "D-STAR";
        QTest::newRow("dpmr") << "dpmr.dis" << "dPMR";
        QTest::newRow("m17 voice") << "m17voice.dis" << "M17";   // from OpenDMR's test tools
        QTest::newRow("m17 message") << "m17sms.dis" << "M17";
        QTest::newRow("nxdn48") << "nxdn48.dis" << "NXDN48";
        QTest::newRow("noise") << "" << "";
    }
    void recordings()
    {
        const QString dir = qEnvironmentVariable("WEBSDRINT_DECODE_SAMPLES");
        if (dir.isEmpty())
            QSKIP("set WEBSDRINT_DECODE_SAMPLES");
        QFETCH(QString, file);
        QFETCH(QString, protocol);
        std::vector<float> in, msg;
        if (file.isEmpty()) {
            in.resize(48000 * 10);
            addNoise(in, 1.0);
        } else {
            QFile f(dir + u'/' + file);
            if (!f.open(QIODevice::ReadOnly))
                QSKIP("no such recording");
            const QByteArray raw = f.readAll();
            const auto* p = reinterpret_cast<const int16_t*>(raw.constData());
            const qsizetype total = raw.size() / 2;
            for (qsizetype i = std::max<qsizetype>(0, total - 48000 * 14); i < total; ++i)
                in.push_back(float(p[i]) / 32768.f);
        }
        Resampler r;
        r.configure(48000, 64000, 12000);
        r.process(in.data(), in.size(), msg);
        Decoder d;
        qint64 audio = 0;
        connect(&d, &Decoder::audio, this, [&](const QByteArray& a) { audio += a.size() / 2; });
        d.start();
        QTest::qWait(500);
        double ph = 0;
        QSet<QString> seen;
        QElapsedTimer clock;
        clock.start();
        for (size_t at = 0; at + 1280 < msg.size(); at += 1280) {
            d.feed(block(msg, at, 1280, 6000, 440e6 + 5e6, ph));
            while (clock.elapsed() < qint64(at / 64))
                QTest::qWait(2);
            const QJsonObject s = d.statusJson();
            if (s.contains(u"protocol"))
                seen << s[u"protocol"].toString();
        }
        QTest::qWait(800);
        qInfo() << seen << d.statusJson() << "audio s" << double(audio) / 32000 << "log" << d.log().size() << d.log().last();
        if (protocol.isEmpty()) {
            QVERIFY(seen.isEmpty());
        } else {
            QCOMPARE(seen, QSet<QString>{protocol});
            QVERIFY(audio > 32000 || file == QLatin1String("m17sms.dis"));
        }
    }
};

QTEST_GUILESS_MAIN(TestDecode)
#include "test_decode.moc"
