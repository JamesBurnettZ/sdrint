// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "device/dongle_label.h"

#include <QtTest>

using namespace sdrint::device;

namespace {
DongleInfo dongle(const QString& id, const QString& maker, const QString& product, const QString& serial, const QString& name = QStringLiteral("Generic RTL2832U OEM"))
{
    DongleInfo d;
    d.id = id;
    d.manufacturer = maker;
    d.product = product;
    d.serial = serial;
    d.name = name;
    return d;
}
} // namespace

class TestDongleLabel : public QObject {
    Q_OBJECT
private slots:
    void brands()
    {
        QCOMPARE(dongleBrand(dongle("a", "Nooelec", "NESDR SMArt v5", "33252447")), QStringLiteral("NESDR SMArt v5"));
        QCOMPARE(dongleBrand(dongle("a", "Realtek", "RTL2838UHIDIR", "00000001")), QStringLiteral("RTL-SDR"));
        QCOMPARE(dongleBrand(dongle("a", "Generic", "RTL2832U", "1")), QStringLiteral("RTL-SDR"));
        QCOMPARE(dongleBrand(dongle("a", "", "", "")), QStringLiteral("RTL-SDR"));
        QCOMPARE(dongleBrand(dongle("a", "RTLSDRBlog", "Blog V4", "1")), QStringLiteral("RTL-SDR Blog V4"));
        QCOMPARE(dongleBrand(dongle("a", "", "", "", "Terratec T Stick PLUS")), QStringLiteral("Terratec T Stick PLUS"));
        DongleInfo net = dongle("net:a", "Nooelec", "NESDR SMArt v5 on falcon", "33252447");
        net.host = QStringLiteral("falcon");
        QCOMPARE(dongleBrand(net), QStringLiteral("NESDR SMArt v5"));
        QCOMPARE(dongleLabels({net}).value("net:a"), QStringLiteral("NESDR SMArt v5 (falcon)"));
    }

    void numberedWhenSeveral()
    {
        const QList<DongleInfo> l = {dongle("usb:1-2", "Realtek", "RTL2838UHIDIR", "00000002"),
                                     dongle("usb:1-1", "Nooelec", "NESDR SMArt v5", "33252447"),
                                     dongle("usb:1-3", "Realtek", "RTL2838UHIDIR", "00000001")};
        const auto labels = dongleLabels(l);
        QCOMPARE(labels.value("usb:1-1"), QStringLiteral("NESDR SMArt v5"));
        QCOMPARE(labels.value("usb:1-3"), QStringLiteral("RTL-SDR #1"));   // lower serial first
        QCOMPARE(labels.value("usb:1-2"), QStringLiteral("RTL-SDR #2"));
        // same serial (common on cheap ones): the port decides
        const auto same = dongleLabels({dongle("usb:2-4", "Realtek", "RTL2838UHIDIR", "00000001"), dongle("usb:2-1", "Realtek", "RTL2838UHIDIR", "00000001")});
        QCOMPARE(same.value("usb:2-1"), QStringLiteral("RTL-SDR #1"));
        QCOMPARE(same.value("usb:2-4"), QStringLiteral("RTL-SDR #2"));
    }
};

QTEST_GUILESS_MAIN(TestDongleLabel)
#include "test_dongle_label.moc"
