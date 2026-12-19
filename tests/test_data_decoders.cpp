// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Pagers, EAS, DTMF, FMS and 9600 baud packets, from signals made here.
// SDRINT_DUMP_DIR=<dir> also writes them as 22050 Hz 16-bit audio, to compare
// with other decoders.
#include "decode/data_decoders.h"

#include <QFile>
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
    QString all() const { return lines.join(u'\n'); }
};

std::vector<float> noisy(std::vector<float> x, double sd, unsigned seed = 7)
{
    std::mt19937 g(seed);
    std::normal_distribution<float> d(0, float(sd));
    for (float& v : x)
        v += d(g);
    return x;
}

// a level held for a symbol
void hold(std::vector<float>& x, double& t, float level, double baud, double rate)
{
    for (; t < 1; t += baud / rate)
        x.push_back(level);
    t -= 1;
}

std::vector<float> tones(const std::vector<int>& bits, double f0, double f1, double baud, double rate)
{
    std::vector<float> x;
    double ph = 0, t = 0;
    for (int b : bits) {
        for (; t < 1; t += baud / rate) {
            ph += 2 * M_PI * (b ? f1 : f0) / rate;
            x.push_back(float(0.5 * std::sin(ph)));
        }
        t -= 1;
    }
    return x;
}

void dump(const char* name, const std::vector<float>& x)
{
    const QString dir = qEnvironmentVariable("SDRINT_DUMP_DIR");
    QFile f(dir + u'/' + QLatin1String(name) + QStringLiteral(".raw"));
    if (dir.isEmpty() || !f.open(QIODevice::WriteOnly))
        return;
    for (float v : x) {
        const auto s = int16_t(std::clamp(v, -1.f, 1.f) * 32000);
        f.write(reinterpret_cast<const char*>(&s), 2);
    }
}

// ---- POCSAG
struct PocsagPage { int address, function; QByteArray text; bool digits; };
std::vector<int> pocsagBits(const std::vector<PocsagPage>& pages)
{
    std::vector<uint32_t> words;
    for (const PocsagPage& p : pages) {
        while (int(words.size() % 16) / 2 != p.address % 8 || words.size() % 2)
            words.push_back(0x7A89C197);
        words.push_back(bchEncode(uint32_t(p.address >> 3) << 2 | uint32_t(p.function)));
        std::vector<int> b;
        for (char c : p.text) {
            const int v = p.digits ? int(QByteArray("0123456789*U -)(").indexOf(c)) : c;
            for (int i = 0; i < (p.digits ? 4 : 7); ++i)
                b.push_back(v >> i & 1);
        }
        for (int i = 0; b.size() % 20; ++i)
            b.push_back(p.digits ? (12 >> (i % 4)) & 1 : 0);
        for (size_t i = 0; i < b.size(); i += 20) {
            uint32_t v = 1;
            for (size_t k = 0; k < 20; ++k)
                v = v << 1 | uint32_t(b[i + k]);
            words.push_back(bchEncode(v));
        }
        words.push_back(0x7A89C197);
    }
    while (words.size() % 16)
        words.push_back(0x7A89C197);
    std::vector<int> bits;
    for (int i = 0; i < 576; ++i)
        bits.push_back(1 - i % 2);
    auto put = [&](uint32_t w) { for (int i = 31; i >= 0; --i) bits.push_back(int(w >> i & 1)); };
    for (size_t i = 0; i < words.size(); ++i) {
        if (i % 16 == 0)
            put(0x7CD215D8);
        put(words[i]);
    }
    return bits;
}
std::vector<float> pocsagSignal(const std::vector<int>& bits, int baud, double rate, float offset = 0)
{
    std::vector<float> x(size_t(rate / 4), 0.f);
    double t = 0;
    for (int b : bits)
        hold(x, t, (b ? -0.75f : 0.75f) + offset, baud, rate);
    x.resize(x.size() + size_t(rate / 4));
    return x;
}

// ---- FLEX
uint32_t flexWord(uint32_t info)   // as sent: lowest bit first
{
    auto rev = [](uint32_t v, int n) { uint32_t r = 0; for (int i = 0; i < n; ++i) r |= (v >> i & 1) << (n - 1 - i); return r; };
    return rev(bchEncode(rev(info, 21)), 32);
}
uint32_t flexSum(uint32_t w)   // fills in the checksum in bits 0-3
{
    w &= ~15u;
    uint32_t s = w >> 20 & 1;
    for (int i = 4; i < 20; i += 4)
        s += w >> i & 15;
    return w | ((15 - s) & 15);
}
using Phase = std::array<uint32_t, 88>;
Phase flexPhase(uint32_t cap, const QByteArray& text, const QByteArray& digits, int part = 3, bool more = false)
{
    Phase w;
    for (size_t i = 0; i < 88; ++i)
        w[i] = i % 2 ? 0 : 0x1FFFFF;
    // two addresses, two vectors, then the messages
    const bool isLong = cap > 1933312;
    uint32_t n = 1;
    if (isLong) {
        const uint32_t v = cap - 0x1F9000;
        w[n++] = v & 0x7FFF;
        w[n++] = (v >> 15) ^ 0x1FFFFF;
    } else {
        w[n++] = cap + 0x8000;
    }
    w[n++] = 1234567 + 0x8000;
    const uint32_t vec = n;
    n += isLong ? 3 : 2;
    w[0] = flexSum(vec << 10 | 0 << 8);
    std::vector<uint32_t> body;
    std::vector<int> ch;
    if (part == 3)
        ch.push_back(0x55);   // signature
    for (char c : text)
        ch.push_back(c);
    while (ch.size() % 3)
        ch.push_back(3);
    for (size_t i = 0; i < ch.size(); i += 3)
        body.push_back(uint32_t(ch[i] | ch[i + 1] << 7 | ch[i + 2] << 14));
    const uint32_t head = uint32_t(more) << 10 | uint32_t(part) << 11 | 5u << 13;
    const uint32_t len = uint32_t(body.size()) + 1;
    if (isLong) {
        w[vec] = flexSum(5 << 4 | n << 7 | len << 14);
        w[vec + 1] = head;
    } else {
        w[vec] = flexSum(5 << 4 | n << 7 | len << 14);
        w[n++] = head;
    }
    for (uint32_t b : body)
        w[n++] = b;
    std::vector<int> b(2, 0);
    for (char c : digits) {
        const int v = c == ' ' ? 12 : int(QByteArray("0123456789*U -)(").indexOf(c));
        for (int i = 0; i < 4; ++i)
            b.push_back(v >> i & 1);
    }
    for (int i = 0; b.size() % 21; ++i)
        b.push_back((12 >> (i % 4)) & 1);
    w[vec + (isLong ? 2 : 1)] = flexSum(3 << 4 | n << 7 | uint32_t(b.size() / 21 - 1) << 14);
    for (size_t i = 0; i < b.size(); i += 21) {
        uint32_t v = 0;
        for (size_t k = 0; k < 21; ++k)
            v |= uint32_t(b[i + k]) << k;
        w[n++] = v;
    }
    return w;
}
std::vector<float> flexSignal(int baud, int levels, const std::vector<Phase>& phases, double rate, float offset = 0, float sign = 1, double ppm = 0)
{
    const uint16_t code = baud == 1600 ? (levels == 2 ? 0x870C : 0xB068) : (levels == 2 ? 0x7B18 : 0xDEA0);
    std::vector<float> x(size_t(rate / 4), 0.f);
    double t = 0;
    rate *= 1 + ppm * 1e-6;
    auto put = [&](float v, double bd) { hold(x, t, 0.8f * sign * v + offset, bd, rate); };
    auto sync = [&](uint32_t v, int n, double bd) { for (int i = n - 1; i >= 0; --i) put(v >> i & 1 ? -1.f : 1.f, bd); };
    sync(0xAAAAAAAA, 32, 1600);
    sync(uint32_t(code) << 16 | 0xA6C6, 32, 1600);
    sync(0xAAAA, 16, 1600);
    sync(~(uint32_t(code) << 16 | 0xA6C6), 32, 1600);
    const uint32_t fiw = flexWord(flexSum(3 << 4 | 77 << 8));
    for (int i = 0; i < 32; ++i)
        put(fiw >> i & 1 ? 1.f : -1.f, 1600);
    for (int i = 0; i < baud / 40; ++i)
        put(i % 2 ? 1.f : -1.f, baud);
    const int per = baud / 1600;
    for (int i = 0; i < 88 * 32; ++i) {
        const size_t word = size_t(i / 256 * 8 + i % 8);
        const int bit = i % 256 / 8;
        for (int h = 0; h < per; ++h) {
            const size_t p = size_t(h * 2);
            const bool a = flexWord(phases[p][word]) >> bit & 1;
            const bool b = levels == 4 && (flexWord(phases[p + 1][word]) >> bit & 1);
            put((a ? 1.f : -1.f) * (b ? 1 / 3.f : 1.f), baud);
        }
    }
    x.resize(x.size() + size_t(rate / 4));
    return x;
}
} // namespace

class TestDataDecoders : public QObject {
    Q_OBJECT
private slots:
    void bch()
    {
        // the sync-independent constant of the standard: the idle word
        QCOMPARE(bchEncode(0x7A89C197u >> 11), 0x7A89C197u);
        const uint32_t w = bchEncode(0x12345);
        for (int i = 0; i < 32; ++i)
            for (int j = 0; j <= i; ++j) {
                uint32_t bad = w ^ (1u << i);
                if (j != i)
                    bad ^= 1u << j;
                QCOMPARE(bchCorrect(bad), j == i ? 1 : 2);
                QCOMPARE(bad, w);
            }
    }

    void pocsag_data()
    {
        QTest::addColumn<int>("baud");
        QTest::addColumn<float>("offset");
        QTest::addColumn<bool>("inverted");
        for (int b : {512, 1200, 2400}) {
            QTest::addRow("%d", b) << b << 0.f << false;
            QTest::addRow("%d off frequency", b) << b << 0.25f << false;
            QTest::addRow("%d inverted", b) << b << -0.1f << true;
        }
    }
    void pocsag()
    {
        QFETCH(int, baud);
        QFETCH(float, offset);
        QFETCH(bool, inverted);
        const QByteArray longText = "This message is long enough to run over the end of a batch, so that a sync word interrupts it. 0123456789 (end)";
        auto bits = pocsagBits({{1234, 3, "Call home now", false}, {1999999, 0, "555-0123 U", true}, {77, 2, "", false}, {2000003, 3, longText, false}});
        auto clean = pocsagSignal(bits, baud, 22050, offset);
        if (!offset && !inverted)
            dump(qPrintable(QStringLiteral("pocsag%1").arg(baud)), clean);
        auto x = noisy(clean, 0.5 * std::sqrt(1200.0 / baud));
        if (inverted)
            for (float& v : x)
                v = -v;
        QStringList want{QStringLiteral("Address: 1234  Function: 3  Alpha: Call home now"), QStringLiteral("Address: 1999999  Function: 0  Numeric: 555-0123 U"),
                         QStringLiteral("Address: 77  Function: 2"), QStringLiteral("Address: 2000003  Function: 3  Alpha: ") + QString::fromLatin1(longText)};
        for (QString& s : want)
            s.prepend(QStringLiteral("POCSAG%1| ").arg(baud));
        Got g;
        std::array<Pocsag, 3> d;   // only the right one of them says anything
        for (size_t i = 0; i < 3; ++i) {
            d[i].configure(22050, 512 << i == 512 ? 512 : int(1200 << (i - 1)), g.report());
            d[i].process(x.data(), x.size());
        }
        QCOMPARE(g.all(), want.join(u'\n'));
    }

    void flex_data()
    {
        QTest::addColumn<int>("baud");
        QTest::addColumn<int>("levels");
        QTest::addColumn<float>("offset");
        QTest::addColumn<bool>("inverted");
        QTest::addColumn<double>("ppm");
        for (int b : {1600, 3200})
            for (int l : {2, 4}) {
                QTest::addRow("%d/%d", b, l) << b << l << 0.f << false << 0.0;
                QTest::addRow("%d/%d off frequency, clock error", b, l) << b << l << 0.2f << false << 80.0;
                QTest::addRow("%d/%d inverted", b, l) << b << l << -0.1f << true << -80.0;
            }
    }
    void flex()
    {
        QFETCH(int, baud);
        QFETCH(int, levels);
        QFETCH(float, offset);
        QFETCH(bool, inverted);
        QFETCH(double, ppm);
        std::vector<Phase> ph{flexPhase(1000001, "Phase A: server down | check rack 4", "555 0123"), flexPhase(1000002, "Phase B text", "42"),
                              flexPhase(2500003, "Phase C, long address", "911"), flexPhase(1000004, "Phase D text", "1-800")};
        if (baud == 1600 && levels == 2)
            ph[0] = flexPhase(2500003, "Phase C, long address", "911");
        if (!inverted && !offset)
            dump(qPrintable(QStringLiteral("flex%1_%2").arg(baud).arg(levels)), flexSignal(baud, levels, ph, 22050));
        const auto x = noisy(flexSignal(baud, levels, ph, 64000, offset, inverted ? -1 : 1, ppm), levels == 4 ? 0.25 : 0.5);
        Got g;
        Flex f;
        f.configure(64000, g.report());
        f.process(x.data(), x.size());
        const QString all = g.all();
        const auto has = [&](const char* s) { return all.contains(QLatin1String(s)); };
        QVERIFY2(has("|03.077|") && has("0001234567|NUM|"), qPrintable(all));
        QCOMPARE(g.lines.size(), 2 * (baud / 1600) * (levels / 2));
        if (baud == 1600 && levels == 2) {
            QVERIFY2(has("0002500003|ALN|Phase C, long address") && has("NUM|911"), qPrintable(all));
            return;
        }
        QVERIFY2(has("0001000001|ALN|Phase A: server down | check rack 4") && has("NUM|555 0123"), qPrintable(all));
        QCOMPARE(has("0001000002|ALN|Phase B text"), levels == 4);
        QCOMPARE(has("0002500003|ALN|Phase C, long address"), baud == 3200);
        QCOMPARE(has("0001000004|ALN|Phase D text") && has("NUM|1-800"), baud == 3200 && levels == 4);
    }
    void flexInPieces()
    {
        Got g;
        Flex f;
        f.configure(64000, g.report());
        auto x = flexSignal(1600, 2, {flexPhase(1000001, "The first half", "1", 3, true)}, 64000);
        const auto y = flexSignal(1600, 2, {flexPhase(1000001, " and the second", "2", 0, false)}, 64000);
        x.insert(x.end(), y.begin(), y.end());
        f.process(x.data(), x.size());
        QVERIFY2(g.all().contains(QLatin1String("ALN|The first half and the second")) && g.all().count(QLatin1String("ALN")) == 1, qPrintable(g.all()));
    }

    void eas()
    {
        const QByteArray head = "ZCZC-WXR-TOR-039173-039051+0030-1591829-KCLE/NWS-";
        auto burst = [](const QByteArray& s) {
            std::vector<int> b;
            for (char c : QByteArray(16, char(0xAB)) + s)
                for (int i = 0; i < 8; ++i)
                    b.push_back(uint8_t(c) >> i & 1);
            return tones(b, 1562.5, 2083.3333, 520.8333, 22050);
        };
        std::vector<float> x(11025, 0.f);
        for (int i = 0; i < 6; ++i) {
            QByteArray s = i < 3 ? head : QByteArray("NNNN");
            if (i == 0)
                s[20] = 'Q';   // one damaged copy
            const auto b = burst(s);
            x.insert(x.end(), b.begin(), b.end());
            x.resize(x.size() + 22050);
        }
        dump("eas", x);
        x = noisy(x, 0.25);
        x.resize(x.size() + 22050 * 5);
        Got g;
        Eas e;
        e.configure(22050, g.report());
        for (size_t at = 0; at < x.size(); at += 441)
            e.process(x.data() + at, std::min<size_t>(441, x.size() - at));
        QCOMPARE(g.lines, (QStringList{QStringLiteral("EAS| ") + QString::fromLatin1(head), QStringLiteral("EAS| NNNN (end of the alert)")}));
    }

    void dtmf()
    {
        const double lo[] = {697, 770, 852, 941}, hi[] = {1209, 1336, 1477, 1633};
        const QByteArray keys = "123A456B789C*0#D", number = "5550199#A*";
        std::vector<float> x(4000, 0.f);
        for (char c : number) {
            const int k = int(keys.indexOf(c));
            for (int i = 0; i < 22050 * 7 / 100; ++i)
                x.push_back(float(0.3 * std::sin(2 * M_PI * lo[k / 4] * i / 22050) + 0.3 * std::sin(2 * M_PI * hi[k % 4] * i / 22050)));
            x.resize(x.size() + 22050 * 6 / 100);
        }
        x.resize(x.size() + 22050 * 2);
        dump("dtmf", x);
        for (size_t i = 0; i < x.size(); ++i)   // off frequency, with a squelch tone
            x[i] += 0.2f + 0.1f * float(std::sin(2 * M_PI * 100 * double(i) / 22050));
        x = noisy(x, 0.08);
        Got g;
        Dtmf d;
        d.configure(22050, g.report());
        d.process(x.data(), x.size());
        QCOMPARE(g.lines, QStringList{QStringLiteral("DTMF| ") + QString::fromLatin1(number)});
    }

    void fms()
    {
        // service 6, state 9, place 12, vehicle 3456, status 3, to the control room
        uint64_t v = 0;
        for (int d : {6, 9, 1, 2, 3, 4, 5, 6, 3})
            for (int i = 0; i < 4; ++i)
                v = v << 1 | uint64_t(d >> i & 1);
        v = v << 4;
        std::vector<int> high;
        for (int i = 0; i < 40; ++i)
            high.push_back(0);
        auto put = [&](uint64_t w, int n) { for (int i = n - 1; i >= 0; --i) high.push_back(int(~w >> i & 1)); };
        put(0x1A, 8);
        put(v, 40);
        put(uint64_t(Fms::crc(v)) << 1, 8);
        high.resize(high.size() + 10, 0);
        auto x = tones(high, 1200, 1800, 1200, 22050);
        x.insert(x.begin(), 4000, 0.f);
        x.resize(x.size() + 8000);
        dump("fms", x);
        x = noisy(x, 0.15);
        Got g;
        Fms f;
        f.configure(22050, g.report());
        f.process(x.data(), x.size());
        QCOMPARE(g.lines, QStringList{QStringLiteral("FMSFSK| service 6 · state 9 · place 12 · vehicle 3456 · status 3 · to control room")});
    }

    void packet9600()
    {
        const QByteArray f = aprs::buildAx25Ui(QStringLiteral("N0CALL-9"), QStringLiteral("CQ"), {}, "9600 baud test packet");
        std::vector<float> x(4000, 0.f);
        double t = 0;
        uint32_t reg = 0;
        for (uint8_t b : aprs::hdlcEncode(aprs::appendFcs(f), 60, 4)) {
            const uint32_t s = b ^ (reg >> 11 & 1) ^ (reg >> 16 & 1);
            reg = reg << 1 | s;
            hold(x, t, (s ? 0.5f : -0.5f) + 0.1f, 9600, 64000);
        }
        x.resize(x.size() + 4000);
        // 0.3 is at the edge (one noise in six loses the packet), and the noise
        // differs between standard libraries: macOS drew one of those
        x = noisy(x, 0.25);
        QList<QByteArray> got;
        Packet9600 p;
        p.configure(64000, [&](const QByteArray& b) { got << b; });
        p.process(x.data(), x.size());
        QCOMPARE(got, QList<QByteArray>{f});
    }

    // Four minutes of noise, and of speech-like sound, say nothing.
    void quiet_data()
    {
        QTest::addColumn<bool>("voice");
        QTest::newRow("noise") << false;
        QTest::newRow("voice") << true;
    }
    void quiet()
    {
        QFETCH(bool, voice);
        std::vector<float> x(22050 * 240);
        if (voice) {   // harmonics of a wandering pitch, with changing formants
            std::mt19937 rng(3);
            double ph = 0, pitch = 120, formant = 800;
            for (size_t i = 0; i < x.size(); ++i) {
                if (i % 2205 == 0) {
                    pitch = 90 + rng() % 150;
                    formant = 400 + rng() % 2000;
                }
                ph += 2 * M_PI * pitch / 22050;
                for (int h = 1; h < 16; ++h)
                    x[i] += float(0.3 * std::exp(-std::pow((h * pitch - formant) / 300, 2)) * std::sin(h * ph));
            }
        }
        x = noisy(x, voice ? 0.02 : 0.7);
        Got g;
        for (int b : {512, 1200, 2400}) {
            Pocsag p;
            p.configure(22050, b, g.report());
            p.process(x.data(), x.size());
        }
        Flex f;
        f.configure(22050, g.report());
        f.process(x.data(), x.size());
        Eas e;
        e.configure(22050, g.report());
        e.process(x.data(), x.size());
        Dtmf d;
        d.configure(22050, g.report());
        d.process(x.data(), x.size());
        Fms m;
        m.configure(22050, g.report());
        m.process(x.data(), x.size());
        QVERIFY2(g.lines.isEmpty(), qPrintable(g.all()));
    }
};

QTEST_GUILESS_MAIN(TestDataDecoders)
#include "test_data_decoders.moc"
