// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// The waterfall keeps its history when the view is zoomed, moved or resized.
#include "widgets/spectrum_view.h"

#include <QApplication>
#include <QSignalSpy>
#include <QWheelEvent>
#include <QtTest>

using namespace sdrint;
using namespace sdrint::ui;

class TestWaterfall : public QObject {
    Q_OBJECT
    static dsp::SpectrumRow row(double centerHz, double signalHz)
    {
        dsp::SpectrumRow r;
        r.db = QVector<float>(4096, -60.f);
        r.centerHz = centerHz;
        r.sampleRateHz = 2048000;
        const int b = int(std::lround(r.binOf(signalHz)));
        for (int k = b - 8; k <= b + 8; ++k)
            r.db[k] = -10.f;
        return r;
    }
    // how many waterfall lines are bright at this frequency, for a view around centre
    static int bright(SpectrumView& v, double centre, double hz)
    {
        const QImage img = v.grab().toImage();
        const double x = 44 + (0.5 + (hz - centre) / v.viewSpan()) * (v.width() - 52);
        int n = 0;
        for (int y = int(34 + 0.45 * (img.height() - 34)); y < img.height() - 4; ++y)   // where the waterfall begins
            n += qRed(img.pixel(int(x), y)) > 200;
        return n;
    }
private slots:
    void survivesZoom()
    {
        SpectrumView v(QStringLiteral("radio"));
        v.setWaterfall(true);
        v.setAutoRange(false, -70, 0);
        v.resize(800, 600);
        v.show();
        QVERIFY(QTest::qWaitForWindowExposed(&v));
        const double f = 460.45e6;
        v.setView(f, 100e3);
        for (int i = 0; i < 100; ++i)
            v.push(row(460.3e6, f));
        QVERIFY(qAbs(bright(v, f, f) - 100) <= 2);
        for (double span : {25e3, 500e3, 1e6, 100e3}) {   // in, out, back; no new rows
            v.setView(f, span);
            const int n = bright(v, f, f);
            QVERIFY2(qAbs(n - 100) <= 2, qPrintable(QStringLiteral("%1 lines at %2 Hz").arg(n).arg(span)));
        }
        v.resize(700, 640);
        QVERIFY(qAbs(bright(v, f, f) - 100) <= 2);
        // the dongle moves; what was received before stays at its frequency
        for (int i = 0; i < 20; ++i)
            v.push(row(460.6e6, f));
        QVERIFY(qAbs(bright(v, f, f) - 120) <= 2);
        QVERIFY(bright(v, f, f + 30e3) <= 2);   // only the edge
    }

    // A click in the spectrum or the waterfall gives the frequency of the line
    // under the mouse, once even if it is a double-click.
    void clickTunes()
    {
        SpectrumView v(QStringLiteral("radio"));
        v.setWaterfall(true);
        v.resize(800, 600);
        v.show();
        QVERIFY(QTest::qWaitForWindowExposed(&v));
        const double f = 460.45e6;
        v.setView(f, 100e3);
        v.push(row(460.3e6, f));
        QSignalSpy spy(&v, &SpectrumView::clicked), ctrl(&v, &SpectrumView::ctrlClicked);
        const int x = int(44 + (v.width() - 52) * 0.75);   // a quarter of the span above the middle
        for (int y : {100, 500}) {
            spy.clear();
            QTest::mouseClick(&v, Qt::LeftButton, {}, QPoint(x, y));
            QCOMPARE(spy.size(), 1);
            QVERIFY2(qAbs(spy[0][0].toDouble() - (f + 25e3)) < 600, qPrintable(QString::number(spy[0][0].toDouble(), 'f', 0)));
            QTest::qWait(QApplication::doubleClickInterval() + 50);
        }
        spy.clear();
        QTest::mouseClick(&v, Qt::LeftButton, {}, QPoint(x, 100));
        QTest::mouseDClick(&v, Qt::LeftButton, {}, QPoint(x, 100));   // only sends the second half
        QCOMPARE(spy.size(), 1);
        QCOMPARE(ctrl.size(), 0);
        QTest::mouseClick(&v, Qt::LeftButton, Qt::ControlModifier, QPoint(x, 100));
        QCOMPARE(ctrl.size(), 1);
    }

    // The wheel: what is under the mouse stays under it.
    void wheelZoomsAtMouse()
    {
        SpectrumView v(QStringLiteral("radio"));
        v.setWaterfall(true);
        v.resize(800, 600);
        v.show();
        QVERIFY(QTest::qWaitForWindowExposed(&v));
        const double f = 460.45e6;
        v.setView(f, 500e3);
        v.push(row(460.3e6, f));
        const double spans[] = {500e3, 200e3, 100e3, 50e3, 100e3, 500e3};
        double under = 0, span = spans[0];
        connect(&v, &SpectrumView::zoomed, &v, [&](int, double hz, double across) {
            under = hz;
            v.setView(hz - (across - 0.5) * span, span);   // as the signal tab does
        });
        const QPointF pos(44 + (v.width() - 52) * 0.7, 500);
        const double start = f + 0.2 * 500e3;
        for (double s : spans) {
            span = s;
            QWheelEvent e(pos, v.mapToGlobal(pos), {}, QPoint(0, 120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
            QApplication::sendEvent(&v, &e);
            QVERIFY2(qAbs(under - start) < 2000, qPrintable(QStringLiteral("%1 Hz off at %2").arg(under - start).arg(s)));
        }
    }
};

QTEST_MAIN(TestWaterfall)
#include "test_waterfall.moc"
