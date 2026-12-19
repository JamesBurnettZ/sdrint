// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "dsp/fft.h"
#include "dsp/spectrum_tap.h"

#include <QRandomGenerator>
#include <QtTest>
#include <cmath>

using namespace sdrint::dsp;

namespace {
std::vector<cf> tone(int n, double cyclesPerSample, double amp, double phase = 0)
{
    std::vector<cf> v(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        const double a = 2 * M_PI * cyclesPerSample * i + phase;
        v[size_t(i)] = cf(float(amp * std::cos(a)), float(amp * std::sin(a)));
    }
    return v;
}

int argmax(const QVector<float>& v)
{
    int b = 0;
    for (int i = 1; i < v.size(); ++i)
        if (v[i] > v[b])
            b = i;
    return b;
}
} // namespace

class TestFft : public QObject {
    Q_OBJECT
private slots:
    void matchesDft_data()
    {
        QTest::addColumn<int>("n");
        QTest::newRow("512") << 512;
        QTest::newRow("1024") << 1024;
        QTest::newRow("2048") << 2048;
    }
    void matchesDft()
    {
        QFETCH(int, n);
        QRandomGenerator rng(1234 + n);
        std::vector<cf> x(static_cast<size_t>(n));
        for (auto& v : x)
            v = cf(float(rng.generateDouble() * 2 - 1), float(rng.generateDouble() * 2 - 1));
        std::vector<cf> y = x;
        Fft fft(n);
        fft.forward(y.data());
        double maxErr = 0;
        for (int k = 0; k < n; ++k) {
            std::complex<double> s = 0;
            for (int t = 0; t < n; ++t) {
                const double a = -2 * M_PI * double(k) * t / n;
                s += std::complex<double>(x[size_t(t)]) * std::complex<double>(std::cos(a), std::sin(a));
            }
            maxErr = std::max(maxErr, std::abs(s - std::complex<double>(y[size_t(k)])));
        }
        // relative to the typical magnitude sqrt(n)
        QVERIFY2(maxErr / std::sqrt(double(n)) < 1e-4, qPrintable(QString::number(maxErr)));
    }

    void rejectsBadSize()
    {
        bool threw = false;
        try {
            Fft f(1000);
        } catch (const std::exception&) {
            threw = true;
        }
        QVERIFY(threw);
    }

    void toneLevelAndBin_data()
    {
        QTest::addColumn<int>("n");
        QTest::addColumn<double>("binPos");
        QTest::addColumn<double>("expectedDb");
        // full-scale tone exactly on a bin: 0 dBFS; half-way between bins:
        // Hann scalloping loss of 1.42 dB. amplitude 0.1 -> -20 dB.
        QTest::newRow("512 on-bin") << 512 << 100.0 << 0.0;
        QTest::newRow("1024 on-bin") << 1024 << 300.0 << 0.0;
        QTest::newRow("2048 half-bin") << 2048 << 700.5 << -1.4236;
        QTest::newRow("1024 negative") << 1024 << -200.0 << 0.0;
    }
    void toneLevelAndBin()
    {
        QFETCH(int, n);
        QFETCH(double, binPos);
        QFETCH(double, expectedDb);
        SpectrumTap tap;
        tap.setSmoothing(false);
        tap.setSampleRate(240000);
        tap.setFftSize(n);
        tap.setRowsPerSecond(20);
        tap.setCenter(144.39e6, 0, false);
        QVector<SpectrumRow> rows;
        tap.setSink([&](SpectrumRow&& r) { rows.append(r); });
        const auto x = tone(240000 / 5, binPos / n, 1.0);
        tap.push(x.data(), x.size());
        QVERIFY(rows.size() >= 3);
        const SpectrumRow& r = rows.last();
        QCOMPARE(r.size(), n);
        const int expectBin = int(std::floor(n / 2 + binPos));
        const int peak = argmax(r.db);
        QVERIFY2(peak == expectBin || peak == expectBin + (binPos != std::floor(binPos) ? 1 : 0),
                 qPrintable(QStringLiteral("peak %1 expected %2").arg(peak).arg(expectBin)));
        QVERIFY2(qAbs(r.db[peak] - expectedDb) < 0.05, qPrintable(QString::number(r.db[peak])));
        // frequency of the peak bin
        QVERIFY(qAbs(r.binFrequency(expectBin) - (144.39e6 + std::floor(binPos) * 240000.0 / n)) < 1e-3);

        // amplitude scaling: 0.1 -> -20 dB
        rows.clear();
        SpectrumTap tap2;
        tap2.setSmoothing(false);
        tap2.setFftSize(n);
        tap2.setSampleRate(240000);
        tap2.setSink([&](SpectrumRow&& r2) { rows.append(r2); });
        const auto y = tone(240000 / 5, std::floor(binPos) / n, 0.1);
        tap2.push(y.data(), y.size());
        QVERIFY(qAbs(rows.last().db[argmax(rows.last().db)] - -20.0) < 0.05);
    }

    void binMapping()
    {
        // APRS: 240 kHz span around the monitored frequency
        const double c = 144.39e6;
        QCOMPARE(binFrequency(c, 240000, 1024, 512), c);
        QCOMPARE(binFrequency(c, 240000, 1024, 0), c - 120000);
        QVERIFY(qAbs(binFrequency(c, 240000, 1024, 1023) - (c + 120000 - 234.375)) < 1e-6);
        QCOMPARE(frequencyToBin(c, 240000, 1024, c + 100000), 512 + 100000 / 234.375);
        // ADS-B: 2 MHz span around 1090 MHz
        const double a = 1090e6;
        QCOMPARE(binFrequency(a, 2e6, 2048, 1024), a);
        QCOMPARE(binFrequency(a, 2e6, 2048, 0), a - 1e6);
        QCOMPARE(binFrequency(a, 2e6, 512, 384), a + 500000);
        QCOMPARE(frequencyToBin(a, 2e6, 2048, a - 250000), 1024 - 256.0);
    }

    void rowRateAndBudget()
    {
        SpectrumTap tap;
        tap.setSampleRate(2e6);
        tap.setFftSize(2048);
        tap.setRowsPerSecond(20);
        tap.setMaxFftsPerRow(8);
        int rows = 0;
        int maxAvg = 0;
        tap.setSink([&](SpectrumRow&& r) {
            ++rows;
            maxAvg = std::max(maxAvg, r.fftsAveraged);
        });
        std::vector<cf> x(16384, cf(0.01f, 0));
        for (int i = 0; i < 2000000 / 16384 * 2; ++i)   // ~2 s of samples
            tap.push(x.data(), x.size());
        QVERIFY2(rows >= 38 && rows <= 41, qPrintable(QString::number(rows)));
        QCOMPARE(maxAvg, 8);
        // settings change takes effect at the next row
        tap.setFftSize(512);
        tap.setRowsPerSecond(40);
        rows = 0;
        int lastSize = 0;
        tap.setSink([&](SpectrumRow&& r) {
            ++rows;
            lastSize = r.size();
        });
        for (int i = 0; i < 2000000 / 16384; ++i)
            tap.push(x.data(), x.size());
        QCOMPARE(lastSize, 512);
        QVERIFY2(rows >= 38 && rows <= 41, qPrintable(QString::number(rows)));
    }

    void busDropsInsteadOfBlocking()
    {
        SpectrumBus bus;
        int got = 0;
        connect(&bus, &SpectrumBus::rowReady, this, [&](const SpectrumRow&) { ++got; });
        for (int i = 0; i < 10; ++i) {
            SpectrumRow r;
            r.source = QStringLiteral("adsb");
            r.db.resize(8);
            bus.offer(std::move(r));
        }
        QCOMPARE(bus.dropped(), 9u);    // UI did not run yet: only the latest is kept
        QTRY_COMPARE(got, 1);
    }
};

QTEST_GUILESS_MAIN(TestFft)
#include "test_fft.moc"
