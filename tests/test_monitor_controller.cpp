// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "collectors/monitor_controller.h"
#include "fake_backend.h"

#include <QtTest>

using namespace sdrint;
using namespace sdrint::device;
using namespace sdrint::test;

namespace {
class DummyCollector : public Collector {
public:
    DummyCollector(QString n, QString s) : m_name(std::move(n)), m_src(std::move(s)) {}
    QString name() const override { return m_name; }
    QString source() const override { return m_src; }
    TuneConfig tuneConfig() const override { return {}; }
    double displayCenterHz() const override { return 0; }
    double sampleRate() const override { return 240000; }
    void setSpectrumOptions(int, int) override {}
    void onSamples(const uint8_t*, size_t n) override { bytes += n; }
    std::atomic<quint64> bytes{0};

private:
    QString m_name, m_src;
};

struct Rig {
    FakeBackend be;
    DeviceArbiter arb{&be};
    MonitorController ctl{&arb};
    DummyCollector aprs{QStringLiteral("APRS"), QStringLiteral("aprs")};
    DummyCollector adsb{QStringLiteral("ADS-B"), QStringLiteral("adsb")};
    explicit Rig(int dongles) : be(dongles)
    {
        ctl.setRetryEnabled(false);
        ctl.addCollector(&aprs, std::shared_ptr<SampleSink>(&aprs, [](SampleSink*) {}));
        ctl.addCollector(&adsb, std::shared_ptr<SampleSink>(&adsb, [](SampleSink*) {}));
        ctl.setDevices(be.enumerate());
    }
    ~Rig()
    {
        arb.stopAll();
        arb.waitIdle(3000);
    }
    OwnerState st(const char* s) { return ctl.status(QString::fromLatin1(s)).state; }
};
} // namespace

class TestMonitorController : public QObject {
    Q_OBJECT
private slots:
    void noDongle()
    {
        Rig r(0);
        QCOMPARE(r.ctl.mode(), PanelMode::NoDongle);
        r.ctl.monitor(QStringLiteral("aprs"));
        QCOMPARE(r.st("aprs"), OwnerState::Stopped);
        QCOMPARE(r.ctl.statusBarText(), QStringLiteral("No dongle"));
        QCOMPARE(r.ctl.dongleSummary(), QStringLiteral("No usable dongle"));
    }

    void oneDongleExclusiveButtons()
    {
        Rig r(1);
        QCOMPARE(r.ctl.mode(), PanelMode::Exclusive);
        QCOMPARE(r.ctl.assignedDevice(QStringLiteral("aprs")), QStringLiteral("fake:0"));
        QCOMPARE(r.ctl.assignedDevice(QStringLiteral("adsb")), QStringLiteral("fake:0"));
        QCOMPARE(r.ctl.statusBarText(), QStringLiteral("Stopped (1 dongle)"));
        QVERIFY(r.ctl.dongleSummary().startsWith(QStringLiteral("1 dongle: ")));

        r.ctl.monitor(QStringLiteral("adsb"));
        QTRY_COMPARE(r.st("adsb"), OwnerState::Running);
        QCOMPARE(r.ctl.activeExclusive(), QStringLiteral("adsb"));
        QCOMPARE(r.ctl.statusBarText(), QStringLiteral("Monitoring: ADS-B (1 dongle)"));

        // pressing the other source switches over automatically
        r.ctl.monitor(QStringLiteral("aprs"));
        QCOMPARE(r.st("aprs"), OwnerState::Switching);
        QVERIFY(r.ctl.statusBarText().startsWith(QStringLiteral("Switching...")));
        QCOMPARE(r.st("adsb"), OwnerState::Stopped);
        QCOMPARE(r.ctl.status(QStringLiteral("adsb")).message, QStringLiteral("stopped (dongle taken by APRS)"));
        QTRY_COMPARE(r.st("aprs"), OwnerState::Running);
        QCOMPARE(r.ctl.activeSources(), QStringList{QStringLiteral("aprs")});   // exactly one active
        QCOMPARE(r.ctl.statusBarText(), QStringLiteral("Monitoring: APRS (1 dongle)"));
        const quint64 adsbBytes = r.adsb.bytes.load();
        QTest::qWait(80);
        QCOMPARE(r.adsb.bytes.load(), adsbBytes);   // only one source produces data

        // startAll turns both on; one dongle can only have one on the air
        r.ctl.startAll();
        QTest::qWait(50);
        QCOMPARE(r.ctl.activeSources().size(), 1);
        QCOMPARE(r.ctl.selectedSources().size(), 2);
        QVERIFY(r.ctl.alternating());

        r.ctl.stopAll();
        QCOMPARE(r.ctl.activeSources().size(), 0);
        QCOMPARE(r.ctl.statusBarText(), QStringLiteral("Stopped (1 dongle)"));
    }

    void twoDonglesIndependentToggles()
    {
        Rig r(2);
        QCOMPARE(r.ctl.mode(), PanelMode::Independent);
        QVERIFY(r.ctl.assignedDevice(QStringLiteral("aprs")) != r.ctl.assignedDevice(QStringLiteral("adsb")));
        QCOMPARE(r.ctl.dongleSummary(), QStringLiteral("2 dongles"));
        r.ctl.toggle(QStringLiteral("aprs"));
        r.ctl.toggle(QStringLiteral("adsb"));
        QTRY_COMPARE(r.st("aprs"), OwnerState::Running);
        QTRY_COMPARE(r.st("adsb"), OwnerState::Running);
        QCOMPARE(r.ctl.statusBarText(), QStringLiteral("Monitoring: APRS + ADS-B (2 dongles)"));
        r.ctl.toggle(QStringLiteral("aprs"));
        QCOMPARE(r.st("aprs"), OwnerState::Stopped);
        QCOMPARE(r.st("adsb"), OwnerState::Running);
        r.ctl.stopAll();
        r.ctl.startAll();
        QTRY_COMPARE(r.st("aprs"), OwnerState::Running);
        QTRY_COMPARE(r.st("adsb"), OwnerState::Running);
    }

    void bothAssignedToSameDongle()
    {
        Rig r(2);
        r.ctl.setPreferredDevice(QStringLiteral("aprs"), QStringLiteral("fake:1"));
        r.ctl.setPreferredDevice(QStringLiteral("adsb"), QStringLiteral("fake:1"));
        QCOMPARE(r.ctl.mode(), PanelMode::Exclusive);
        r.ctl.start(QStringLiteral("aprs"));
        QTRY_COMPARE(r.st("aprs"), OwnerState::Running);
        r.ctl.start(QStringLiteral("adsb"));
        QTRY_COMPARE(r.st("adsb"), OwnerState::Running);
        QCOMPARE(r.st("aprs"), OwnerState::Stopped);
        QCOMPARE(r.ctl.activeSources(), QStringList{QStringLiteral("adsb")});
        QVERIFY(r.ctl.isWaiting(QStringLiteral("aprs")));   // still on: waits for its turn
        // un-sharing goes back to independent mode
        r.ctl.setPreferredDevice(QStringLiteral("aprs"), QStringLiteral("fake:0"));
        QCOMPARE(r.ctl.mode(), PanelMode::Independent);
    }

    void hotPlugKeepsOtherRunningAndOffersResume()
    {
        Rig r(2);
        QSignalSpy modeSpy(&r.ctl, &MonitorController::modeChanged);
        r.ctl.startAll();
        QTRY_COMPARE(r.st("aprs"), OwnerState::Running);
        QTRY_COMPARE(r.st("adsb"), OwnerState::Running);
        const QString aprsDev = r.ctl.assignedDevice(QStringLiteral("aprs"));
        const int aprsIdx = aprsDev.mid(5).toInt();

        r.be.setPresent(aprsIdx, false);
        r.ctl.setDevices(r.be.enumerate());
        QCOMPARE(r.ctl.mode(), PanelMode::Exclusive);   // one dongle left
        QVERIFY(!modeSpy.isEmpty());
        QTRY_COMPARE(r.st("aprs"), OwnerState::Error);
        QCOMPARE(r.st("adsb"), OwnerState::Running);   // its own dongle is still present
        QVERIFY(!r.ctl.status(QStringLiteral("aprs")).canResume);

        r.be.setPresent(aprsIdx, true);
        r.ctl.setDevices(r.be.enumerate());
        QCOMPARE(r.ctl.mode(), PanelMode::Independent);
        QVERIFY(r.ctl.status(QStringLiteral("aprs")).canResume);
        r.ctl.resume(QStringLiteral("aprs"));
        QTRY_COMPARE(r.st("aprs"), OwnerState::Running);
        QCOMPARE(r.st("adsb"), OwnerState::Running);
        QCOMPARE(r.ctl.assignedDevice(QStringLiteral("aprs")), aprsDev);
    }

    void threeSourcesOneDongle()
    {
        Rig r(1);
        DummyCollector ism(QStringLiteral("433 MHz"), QStringLiteral("ism"));
        r.ctl.addCollector(&ism, std::shared_ptr<SampleSink>(&ism, [](SampleSink*) {}));
        r.ctl.setDevices(r.be.enumerate());
        QCOMPARE(r.ctl.mode(), PanelMode::Exclusive);
        r.ctl.monitor(QStringLiteral("ism"));
        QTRY_COMPARE(r.st("ism"), OwnerState::Running);
        QCOMPARE(r.ctl.statusBarText(), QStringLiteral("Monitoring: 433 MHz (1 dongle)"));
        r.ctl.monitor(QStringLiteral("adsb"));
        QTRY_COMPARE(r.st("adsb"), OwnerState::Running);
        QCOMPARE(r.st("ism"), OwnerState::Stopped);
        QCOMPARE(r.ctl.status(QStringLiteral("ism")).message, QStringLiteral("stopped (dongle taken by ADS-B)"));
        QCOMPARE(r.ctl.activeSources(), QStringList{QStringLiteral("adsb")});
        r.ctl.stopAll();
        r.arb.waitIdle(2000);
    }

    void threeSourcesTwoDongles()
    {
        Rig r(2);
        DummyCollector ism(QStringLiteral("433 MHz"), QStringLiteral("ism"));
        r.ctl.addCollector(&ism, std::shared_ptr<SampleSink>(&ism, [](SampleSink*) {}));
        r.ctl.setDevices(r.be.enumerate());
        // APRS and ADS-B get their own dongle, 433 shares the first one
        QCOMPARE(r.ctl.mode(), PanelMode::Independent);
        QCOMPARE(r.ctl.assignedDevice(QStringLiteral("ism")), r.ctl.assignedDevice(QStringLiteral("aprs")));
        QVERIFY(r.ctl.assignedDevice(QStringLiteral("adsb")) != r.ctl.assignedDevice(QStringLiteral("aprs")));
        // Start all turns everything on: APRS and 433 alternate on the shared dongle
        r.ctl.startAll();
        QTRY_COMPARE(r.st("aprs"), OwnerState::Running);
        QTRY_COMPARE(r.st("adsb"), OwnerState::Running);
        QCOMPARE(r.st("ism"), OwnerState::Stopped);
        QVERIFY(r.ctl.isWaiting(QStringLiteral("ism")));
        QCOMPARE(r.ctl.statusBarText(),
                 QStringLiteral("Monitoring: APRS + ADS-B + 433 MHz, alternating every 20 s (2 dongles)"));
        // turning 433 off ends the alternation; APRS keeps the dongle
        r.ctl.toggle(QStringLiteral("ism"));
        QVERIFY(!r.ctl.isSelected(QStringLiteral("ism")));
        QVERIFY(!r.ctl.alternating());
        QCOMPARE(r.st("aprs"), OwnerState::Running);
        QCOMPARE(r.ctl.statusBarText(), QStringLiteral("Monitoring: APRS + ADS-B (2 dongles)"));
        // turning it back on puts it on the air now; APRS waits for its turn
        r.ctl.toggle(QStringLiteral("ism"));
        QTRY_COMPARE(r.st("ism"), OwnerState::Running);
        QCOMPARE(r.st("aprs"), OwnerState::Stopped);
        QVERIFY(r.ctl.isWaiting(QStringLiteral("aprs")));
        QCOMPARE(r.st("adsb"), OwnerState::Running);
        // a 433 dongle of its own in Settings
        r.ctl.stopAll();
        r.arb.waitIdle(2000);
        r.ctl.setPreferredDevice(QStringLiteral("aprs"), QStringLiteral("fake:0"));
        r.ctl.setPreferredDevice(QStringLiteral("adsb"), QStringLiteral("fake:1"));
        r.ctl.setPreferredDevice(QStringLiteral("ism"), QStringLiteral("fake:1"));
        QCOMPARE(r.ctl.mode(), PanelMode::Independent);
        r.ctl.startAll();
        QTRY_COMPARE(r.st("aprs"), OwnerState::Running);
        QTRY_COMPARE(r.st("adsb"), OwnerState::Running);
        QCOMPARE(r.st("ism"), OwnerState::Stopped);
    }

    // A receiver left on "Automatic" joins the dongle that already takes
    // turns, not the one Settings gave to ADS-B alone.
    void automaticSourceLeavesDedicatedDongleAlone()
    {
        Rig r(2);
        DummyCollector mesh(QStringLiteral("Meshtastic"), QStringLiteral("mesh"));
        DummyCollector meshcore(QStringLiteral("MeshCore"), QStringLiteral("meshcore"));
        r.ctl.addCollector(&mesh, std::shared_ptr<SampleSink>(&mesh, [](SampleSink*) {}));
        r.ctl.addCollector(&meshcore, std::shared_ptr<SampleSink>(&meshcore, [](SampleSink*) {}));
        r.ctl.setDevices(r.be.enumerate());
        r.ctl.setPreferredDevice(QStringLiteral("aprs"), QStringLiteral("fake:1"));
        r.ctl.setPreferredDevice(QStringLiteral("mesh"), QStringLiteral("fake:1"));
        r.ctl.setPreferredDevice(QStringLiteral("adsb"), QStringLiteral("fake:0"));
        QCOMPARE(r.ctl.assignedDevice(QStringLiteral("meshcore")), QStringLiteral("fake:1"));
        QCOMPARE(r.ctl.assignedDevice(QStringLiteral("adsb")), QStringLiteral("fake:0"));
        // with nothing set at all, ADS-B still gets the second dongle to itself
        Rig q(2);
        DummyCollector a(QStringLiteral("A"), QStringLiteral("a")), b(QStringLiteral("B"), QStringLiteral("b"));
        q.ctl.addCollector(&a, std::shared_ptr<SampleSink>(&a, [](SampleSink*) {}));
        q.ctl.addCollector(&b, std::shared_ptr<SampleSink>(&b, [](SampleSink*) {}));
        q.ctl.setDevices(q.be.enumerate());
        QCOMPARE(q.ctl.assignedDevice(QStringLiteral("a")), q.ctl.assignedDevice(QStringLiteral("aprs")));
        QCOMPARE(q.ctl.assignedDevice(QStringLiteral("b")), q.ctl.assignedDevice(QStringLiteral("aprs")));
        QVERIFY(q.ctl.assignedDevice(QStringLiteral("adsb")) != q.ctl.assignedDevice(QStringLiteral("aprs")));
    }

    // after the watchdog resets a dongle that stopped sending samples, the
    // receiver comes back on its own
    void restartsAfterStallReset()
    {
        Rig r(1);
        r.ctl.setRetryEnabled(true);
        r.arb.setStallTimeoutMs(500, 500);
        r.ctl.monitor(QStringLiteral("adsb"));
        QTRY_COMPARE(r.st("adsb"), OwnerState::Running);
        r.be.setWedged(0, true);
        QTRY_COMPARE_WITH_TIMEOUT(r.st("adsb"), OwnerState::Error, 4000);
        QVERIFY(!r.ctl.status(QStringLiteral("adsb")).canResume);   // no button press needed
        QTRY_COMPARE_WITH_TIMEOUT(r.st("adsb"), OwnerState::Running, 6000);
        const quint64 b = r.adsb.bytes.load();
        QTRY_VERIFY(r.adsb.bytes.load() > b);
    }

    void turnsOff()   // "Take turns" off: the one on air keeps the dongle
    {
        Rig r(1);
        r.ctl.setAlternateSeconds(0);
        r.ctl.toggle(QStringLiteral("aprs"));
        QTRY_COMPARE(r.st("aprs"), OwnerState::Running);
        r.ctl.toggle(QStringLiteral("adsb"));
        QTRY_COMPARE(r.st("adsb"), OwnerState::Running);
        QTest::qWait(6000);
        QCOMPARE(r.st("adsb"), OwnerState::Running);
        QVERIFY(r.ctl.isWaiting(QStringLiteral("aprs")));
        r.ctl.setAlternateSeconds(5);   // on again: turns
        QTRY_COMPARE_WITH_TIMEOUT(r.st("aprs"), OwnerState::Running, 8000);
    }

    void alternatesBetweenSelectedSources()
    {
        Rig r(1);
        r.ctl.setAlternateIntervalMsForTest(300);
        r.ctl.toggle(QStringLiteral("aprs"));
        QTRY_COMPARE(r.st("aprs"), OwnerState::Running);
        QVERIFY(!r.ctl.alternating());
        QTest::qWait(500);
        QCOMPARE(r.st("aprs"), OwnerState::Running);   // alone: stays on the air
        r.ctl.toggle(QStringLiteral("adsb"));          // second source: they take turns
        QTRY_COMPARE(r.st("adsb"), OwnerState::Running);
        QVERIFY(r.ctl.alternating());
        QVERIFY(r.ctl.isWaiting(QStringLiteral("aprs")));
        QTRY_COMPARE_WITH_TIMEOUT(r.st("aprs"), OwnerState::Running, 3000);   // its turn came round
        QVERIFY(r.ctl.isWaiting(QStringLiteral("adsb")));
        QTRY_COMPARE_WITH_TIMEOUT(r.st("adsb"), OwnerState::Running, 3000);   // and back again
        // both received data during their turns
        const quint64 a = r.aprs.bytes.load(), b = r.adsb.bytes.load();
        QTest::qWait(900);
        QVERIFY(r.aprs.bytes.load() > a || r.adsb.bytes.load() > b);
        QVERIFY(a > 0 && b > 0);
        // turning the one on the air off hands the dongle to the other, which stays
        r.ctl.toggle(r.ctl.activeSources().value(0));
        QTRY_COMPARE(r.ctl.activeSources().size(), 1);
        const QString left = r.ctl.selectedSources().value(0);
        QCOMPARE(r.ctl.selectedSources().size(), 1);
        QTRY_COMPARE(r.ctl.activeSources(), QStringList{left});
        QTest::qWait(800);
        QCOMPARE(r.ctl.activeSources(), QStringList{left});   // no more turns
        // Stop turns everything off
        r.ctl.toggle(left == QLatin1String("aprs") ? QStringLiteral("adsb") : QStringLiteral("aprs"));
        QVERIFY(r.ctl.alternating());
        r.ctl.stopAll();
        QVERIFY(r.ctl.selectedSources().isEmpty());
        QTRY_VERIFY(r.ctl.activeSources().isEmpty());
        QTest::qWait(700);
        QVERIFY(r.ctl.activeSources().isEmpty());   // the turn timer does not restart anything
        QCOMPARE(r.ctl.statusBarText(), QStringLiteral("Stopped (1 dongle)"));
    }

    void dongleAddedSwitchesMode()
    {
        Rig r(2);
        r.be.setPresent(1, false);
        r.ctl.setDevices(r.be.enumerate());
        QCOMPARE(r.ctl.mode(), PanelMode::Exclusive);
        r.ctl.monitor(QStringLiteral("aprs"));
        QTRY_COMPARE(r.st("aprs"), OwnerState::Running);
        r.be.setPresent(1, true);
        r.ctl.setDevices(r.be.enumerate());
        QCOMPARE(r.ctl.mode(), PanelMode::Independent);
        QCOMPARE(r.st("aprs"), OwnerState::Running);   // keeps running on its dongle
        QCOMPARE(r.ctl.assignedDevice(QStringLiteral("aprs")), QStringLiteral("fake:0"));
        QCOMPARE(r.ctl.assignedDevice(QStringLiteral("adsb")), QStringLiteral("fake:1"));
    }
};

QTEST_GUILESS_MAIN(TestMonitorController)
#include "test_monitor_controller.moc"
