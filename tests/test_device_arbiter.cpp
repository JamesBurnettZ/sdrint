// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "device/device_monitor.h"
#include "fake_backend.h"

#include <QSignalSpy>
#include <QtTest>

using namespace sdrint;
using namespace sdrint::device;
using namespace sdrint::test;

class TestDeviceArbiter : public QObject {
    Q_OBJECT

    static TuneConfig cfg() { return TuneConfig{}; }

private slots:
    void oneDongleHandOverBothDirections()
    {
        FakeBackend be(1);
        DeviceArbiter arb(&be);
        auto aprs = std::make_shared<CountingSink>();
        auto adsb = std::make_shared<CountingSink>();

        arb.start(QStringLiteral("APRS"), QStringLiteral("fake:0"), cfg(), aprs);
        QTRY_COMPARE(arb.state(QStringLiteral("APRS")), OwnerState::Running);
        QTRY_VERIFY(aprs->bytes.load() > 0);
        QCOMPARE(arb.ownerOfDevice(QStringLiteral("fake:0")), QStringLiteral("APRS"));

        QSignalSpy spy(&arb, &DeviceArbiter::stateChanged);
        arb.start(QStringLiteral("ADS-B"), QStringLiteral("fake:0"), cfg(), adsb);
        // the old owner is stopped and told why; the new one is switching
        QCOMPARE(arb.state(QStringLiteral("APRS")), OwnerState::Stopped);
        QCOMPARE(arb.message(QStringLiteral("APRS")), QStringLiteral("stopped (dongle taken by ADS-B)"));
        QCOMPARE(arb.state(QStringLiteral("ADS-B")), OwnerState::Switching);
        QTRY_COMPARE(arb.state(QStringLiteral("ADS-B")), OwnerState::Running);
        QCOMPARE(be.opens(0), 2);
        // only one owner at a time: APRS no longer receives samples
        const quint64 aprsBytes = aprs->bytes.load();
        QTest::qWait(100);
        QCOMPARE(aprs->bytes.load(), aprsBytes);
        QVERIFY(adsb->bytes.load() > 0);
        QCOMPARE(arb.ownerOfDevice(QStringLiteral("fake:0")), QStringLiteral("ADS-B"));

        // and back again
        arb.start(QStringLiteral("APRS"), QStringLiteral("fake:0"), cfg(), aprs);
        QCOMPARE(arb.message(QStringLiteral("ADS-B")), QStringLiteral("stopped (dongle taken by APRS)"));
        QTRY_COMPARE(arb.state(QStringLiteral("APRS")), OwnerState::Running);
        QCOMPARE(be.opens(0), 3);
        QCOMPARE(arb.state(QStringLiteral("ADS-B")), OwnerState::Stopped);

        arb.stop(QStringLiteral("APRS"));
        QCOMPARE(arb.state(QStringLiteral("APRS")), OwnerState::Stopped);
        QTRY_VERIFY(!be.isOpen(0));
        QVERIFY(arb.waitIdle(2000));
    }

    // A dongle that stops sending samples (and ignores cancel) is reset by
    // the watchdog: the owner gets an error it recovers from, and a stop
    // that never completes is broken the same way.
    void wedgedDongleIsReset()
    {
        FakeBackend be(1);
        DeviceArbiter arb(&be);
        arb.setStallTimeoutMs(600, 600);
        auto sink = std::make_shared<CountingSink>();
        arb.start(QStringLiteral("ADS-B"), QStringLiteral("fake:0"), cfg(), sink);
        QTRY_COMPARE(arb.state(QStringLiteral("ADS-B")), OwnerState::Running);
        QTRY_VERIFY(sink->bytes.load() > 0);
        be.setWedged(0, true);
        QTRY_COMPARE_WITH_TIMEOUT(arb.state(QStringLiteral("ADS-B")), OwnerState::Error, 4000);
        QCOMPARE(arb.message(QStringLiteral("ADS-B")), DeviceArbiter::stalledMessage());
        QCOMPARE(be.resets(0), 1);
        QTRY_VERIFY(!be.isOpen(0));
        // it works again after the reset
        const quint64 before = sink->bytes.load();
        arb.start(QStringLiteral("ADS-B"), QStringLiteral("fake:0"), cfg(), sink);
        QTRY_COMPARE(arb.state(QStringLiteral("ADS-B")), OwnerState::Running);
        QTRY_VERIFY(sink->bytes.load() > before);

        // wedged while handing over to another owner
        be.setWedged(0, true);
        auto other = std::make_shared<CountingSink>();
        arb.start(QStringLiteral("MeshCore"), QStringLiteral("fake:0"), cfg(), other);
        QTRY_COMPARE_WITH_TIMEOUT(arb.state(QStringLiteral("MeshCore")), OwnerState::Running, 4000);
        QCOMPARE(be.resets(0), 2);
        QTRY_VERIFY(other->bytes.load() > 0);
        arb.stopAll();
        QVERIFY(arb.waitIdle(3000));
    }

    void stuckReleaseEventuallySucceeds()
    {
        FakeBackend be(1);
        be.setReleaseDelay(0, 800);   // USB device stays busy 0.8 s after closing
        DeviceArbiter arb(&be);
        arb.setOpenTimeoutMs(3000);
        auto a = std::make_shared<CountingSink>();
        auto b = std::make_shared<CountingSink>();
        arb.start(QStringLiteral("A"), QStringLiteral("fake:0"), cfg(), a);
        QTRY_COMPARE(arb.state(QStringLiteral("A")), OwnerState::Running);
        arb.start(QStringLiteral("B"), QStringLiteral("fake:0"), cfg(), b);
        QTRY_COMPARE_WITH_TIMEOUT(arb.state(QStringLiteral("B")), OwnerState::Starting, 2000);
        QTRY_COMPARE_WITH_TIMEOUT(arb.state(QStringLiteral("B")), OwnerState::Running, 4000);
        QTRY_VERIFY(b->bytes.load() > 0);
    }

    void releaseNeverSucceedsReportsError()
    {
        FakeBackend be(1);
        be.setNeverRelease(0, true);
        DeviceArbiter arb(&be);
        arb.setOpenTimeoutMs(1000);
        auto a = std::make_shared<CountingSink>();
        auto b = std::make_shared<CountingSink>();
        arb.start(QStringLiteral("A"), QStringLiteral("fake:0"), cfg(), a);
        QTRY_COMPARE(arb.state(QStringLiteral("A")), OwnerState::Running);
        arb.start(QStringLiteral("B"), QStringLiteral("fake:0"), cfg(), b);
        QTRY_COMPARE_WITH_TIMEOUT(arb.state(QStringLiteral("B")), OwnerState::Error, 4000);
        QVERIFY(!arb.message(QStringLiteral("B")).isEmpty());
        QCOMPARE(b->bytes.load(), 0u);
        QVERIFY(arb.waitIdle(2000));
    }

    void twoDonglesIndependent()
    {
        FakeBackend be(2);
        DeviceArbiter arb(&be);
        auto a = std::make_shared<CountingSink>();
        auto b = std::make_shared<CountingSink>();
        arb.start(QStringLiteral("APRS"), QStringLiteral("fake:0"), cfg(), a);
        arb.start(QStringLiteral("ADS-B"), QStringLiteral("fake:1"), cfg(), b);
        QTRY_COMPARE(arb.state(QStringLiteral("APRS")), OwnerState::Running);
        QTRY_COMPARE(arb.state(QStringLiteral("ADS-B")), OwnerState::Running);
        QTRY_VERIFY(a->bytes.load() > 0 && b->bytes.load() > 0);
        QCOMPARE(a->lastTag.load(), 1);
        QCOMPARE(b->lastTag.load(), 11);
        arb.stop(QStringLiteral("APRS"));
        QTRY_VERIFY(!be.isOpen(0));
        QCOMPARE(arb.state(QStringLiteral("ADS-B")), OwnerState::Running);
        QVERIFY(be.isOpen(1));
        arb.stopAll();
        QVERIFY(arb.waitIdle(2000));
    }

    void unplugAndReplugWhileInUse()
    {
        FakeBackend be(1);
        DeviceArbiter arb(&be);
        arb.setOpenTimeoutMs(500);
        auto a = std::make_shared<CountingSink>();
        arb.start(QStringLiteral("APRS"), QStringLiteral("fake:0"), cfg(), a);
        QTRY_COMPARE(arb.state(QStringLiteral("APRS")), OwnerState::Running);
        be.setPresent(0, false);
        QTRY_COMPARE(arb.state(QStringLiteral("APRS")), OwnerState::Error);
        QVERIFY(arb.message(QStringLiteral("APRS")).contains(QStringLiteral("disconnected")));
        QVERIFY(!arb.deviceBusy(QStringLiteral("fake:0")));
        // starting while unplugged fails cleanly
        arb.start(QStringLiteral("APRS"), QStringLiteral("fake:0"), cfg(), a);
        QTRY_COMPARE_WITH_TIMEOUT(arb.state(QStringLiteral("APRS")), OwnerState::Error, 3000);
        // replug and resume
        be.setPresent(0, true);
        arb.start(QStringLiteral("APRS"), QStringLiteral("fake:0"), cfg(), a);
        QTRY_COMPARE(arb.state(QStringLiteral("APRS")), OwnerState::Running);
        const quint64 before = a->bytes.load();
        QTRY_VERIFY(a->bytes.load() > before);
        arb.stopAll();
        QVERIFY(arb.waitIdle(2000));
    }

    void monitorReportsChanges()
    {
        FakeBackend be(2);
        DeviceMonitor mon(&be, 50);
        QSignalSpy spy(&mon, &DeviceMonitor::devicesChanged);
        mon.start();
        QTRY_COMPARE(spy.size(), 1);
        QCOMPARE(mon.devices().size(), 2);
        be.setPresent(1, false);
        QTRY_COMPARE(spy.size(), 2);
        QCOMPARE(mon.devices().size(), 1);
        QTest::qWait(200);
        QCOMPARE(spy.size(), 2);   // no change, no signal
        be.setPresent(1, true);
        QTRY_COMPARE(spy.size(), 3);
    }
};

QTEST_GUILESS_MAIN(TestDeviceArbiter)
#include "test_device_arbiter.moc"
