// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// SCL, the language the AMBE+2 decoder is distributed in, and that decoder.
extern "C" {
#include "mbelib.h"
}
#include "scl/ambe2.h"
#include "scl/scl.h"

#include <QFile>
#include <QtTest>

using namespace sdrint::scl;

namespace {
std::shared_ptr<const Program> build(const char* src)
{
    Error e;
    auto p = compile(src, &e);
    if (!p)
        qWarning("%s", e.text().c_str());
    return p;
}
Slot num(std::int64_t v)
{
    Slot s;
    s.i = v;
    return s;
}
} // namespace

class TestScl : public QObject {
    Q_OBJECT
private slots:
    void arithmetic()
    {
        auto p = build(R"(
            const int T[3] = {10, 20, 30};
            int fib(int n) { if (n < 2) return n; return fib(n - 1) + fib(n - 2); }
            int sum(int a[4]) { int s = 0; int i; for (i = 0; i < 4; i++) s += a[i]; return s; }
            int work(int x) {
                int a[4];
                int i = 0;
                while (1) { if (i >= 4) break; a[i] = T[i % 3] + x; i++; }
                float f = 7 / 2;              // whole numbers divide as whole numbers
                float g = 7.0 / 2;
                int bits = (1 << 4) | 3 ^ 1;
                return sum(a) + fib(10) + int(f * 10.0) + int(g * 10.0) + bits + -7 / 2 + -7 % 3;
            })");
        QVERIFY(p);
        Machine m(p);
        Slot r;
        QVERIFY(m.call(*p->function("work"), {num(1)}, &r));
        // 10+20+30+10 + 4, 55, 30, 35, 18, -3, -1
        QCOMPARE(r.i, 74 + 55 + 30 + 35 + 18 - 3 - 1);
    }

    void structsAndArrays()
    {
        auto p = build(R"(
            struct s { int n; float v[3]; };
            void fill(s x, int k[2][3]) { int i; for (i = 0; i < 3; i++) { x.v[i] = float(k[1][i]) * 0.5; } x.n = 3; }
            )");
        QVERIFY(p);
        Machine m(p);
        const int st = m.reserve(p->structDef("s")->size), k = m.reserve(6);
        for (int i = 0; i < 6; ++i)
            m.at(k + i)->i = i;
        QVERIFY(m.call(*p->function("fill"), {num(st), num(k)}));
        QCOMPARE(m.at(st)->i, 3);
        QCOMPARE(m.at(st + 1 + 2)->f, 2.5);
    }

    // a hostile or broken source cannot leave its arrays or run for ever
    void sandbox()
    {
        auto p = build("int f(int i) { int a[4]; a[i] = 1; return a[0]; }\n"
                       "int g() { while (1) { } return 0; }\n"
                       "int h(int n) { return h(n + 1); }\n"
                       "int d(int n) { return 10 / n; }\n");
        QVERIFY(p);
        Machine m(p);
        Slot r;
        QVERIFY(m.call(*p->function("f"), {num(3)}, &r));
        QVERIFY(!m.call(*p->function("f"), {num(4)}, &r));
        QVERIFY(m.error().find("outside") != std::string::npos);
        QVERIFY(!m.call(*p->function("f"), {num(-1)}, &r));
        QVERIFY(!m.call(*p->function("g"), {}, &r));
        QVERIFY(!m.call(*p->function("h"), {num(0)}, &r));
        QVERIFY(!m.call(*p->function("d"), {num(0)}, &r));
        QVERIFY(m.call(*p->function("d"), {num(5)}, &r));
        QCOMPARE(r.i, 2);
    }

    void errors_data()
    {
        QTest::addColumn<QString>("source");
        QTest::newRow("undeclared") << "int f() { return x; }";
        QTest::newRow("float to int") << "int f() { int a = 1.5; return a; }";
        QTest::newRow("constant") << "const int T[1] = {1}; void f() { T[0] = 2; }";
        QTest::newRow("table passed") << "const int T[2] = {1, 2}; int g(int a[2]) { return a[0]; } int f() { return g(T); }";
        QTest::newRow("wrong size") << "int g(int a[3]) { return a[0]; } int f() { int b[2]; return g(b); }";
        QTest::newRow("count") << "const float T[3] = {1, 2};";
        QTest::newRow("shift float") << "int f() { return 1.0 << 2; }";
        QTest::newRow("break") << "void f() { break; }";
        QTest::newRow("later function") << "int f() { return g(); } int g() { return 1; }";
        QTest::newRow("unclosed") << "int f() { return 1;";
        QTest::newRow("character") << "int f() { return 1 @ 2; }";
    }
    void errors()
    {
        QFETCH(QString, source);
        Error e;
        QVERIFY(!compile(source.toStdString(), &e));
        QVERIFY(!e.message.empty());
    }

    // the AMBE+2 source of the cmbe repository, as sdrint compiles it
    void ambe2()
    {
        QFile f(QStringLiteral(SDRINT_CODECS_DIR "/ambe2.scl"));
        if (!f.open(QIODevice::ReadOnly))
            QSKIP("no copy of the cmbe repository beside sdrint (SDRINT_CODECS_DIR)");
        std::string error, version;
        QVERIFY2(sdrint::codec::installAmbe2(f.readAll().toStdString(), &error, &version), error.c_str());
        QCOMPARE(version, std::string("1.0"));
        QVERIFY(sdrint_ambe2_ready());

        // a frame without errors: Golay corrects nothing
        char fr[4][24] = {};
        char d[49];
        QCOMPARE(sdrint_ambe2_ecc_c0(fr), 0);
        QCOMPARE(sdrint_ambe2_ecc_data(fr, d), 0);
        QCOMPARE(sdrint_ambe2_demodulate(fr), 0);   // C0 of 0 still scrambles C1
        QVERIFY(std::any_of(&fr[1][0], &fr[1][23], [](char c) { return c != 0; }));
        // one bit flipped in C1 is corrected
        char fr2[4][24] = {};
        fr2[1][15] = 1;
        QCOMPARE(sdrint_ambe2_ecc_data(fr2, d), 1);

        mbe_parms cur{}, prev{}, enh{};
        mbe_initMbeParms(&cur, &prev, &enh);
        char bits[49] = {};
        // b0 = 124: silence, L = 14
        for (int i : {0, 1, 2, 3, 37})
            bits[i] = 1;
        QCOMPARE(sdrint_ambe2_decode_parms(bits, &cur, &prev), 0);
        QCOMPARE(cur.L, 14);
        QVERIFY(std::abs(cur.w0 - float(2 * M_PI / 32)) < 1e-5f);
        // b0 = 120: erasure
        char erased[49] = {};
        for (int i : {0, 1, 2, 3})
            erased[i] = 1;
        QCOMPARE(sdrint_ambe2_decode_parms(erased, &cur, &prev), 2);
        // b0 = 0: voice; L and w0 from the tables
        char voice[49] = {};
        QCOMPARE(sdrint_ambe2_decode_parms(voice, &cur, &prev), 0);
        QCOMPARE(cur.L, 9);
        QVERIFY(std::abs(cur.w0 - float(0.049971 * 2 * M_PI)) < 1e-5f);
        for (int l = 1; l <= cur.L; ++l)
            QVERIFY(std::isfinite(cur.Ml[l]) && cur.Ml[l] > 0);

        sdrint::codec::removeAmbe2();
        QVERIFY(!sdrint_ambe2_ready());
        QCOMPARE(sdrint_ambe2_ecc_c0(fr), -1);
    }
};

QTEST_GUILESS_MAIN(TestScl)
#include "test_scl.moc"
