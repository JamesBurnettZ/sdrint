// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// sdrint-probe: the signal engine without a window, for testing dongles and
// decoders.   sdrint-probe --tune 460.45,460.175 --seconds 30
//             sdrint-probe --sweep 450-470 --seconds 60
#include "core/app_paths.h"
#include "engine.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QTimer>
#include <cstdio>
#include <ctime>

using namespace sdrint;

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("sdrint"));
    QCommandLineParser p;
    p.addHelpOption();
    p.addOptions({{QStringLiteral("tune"), QStringLiteral("Frequencies in MHz."), QStringLiteral("list")},
                  {QStringLiteral("sweep"), QStringLiteral("Range in MHz, e.g. 450-470."), QStringLiteral("range")},
                  {QStringLiteral("threshold"), QStringLiteral("Sweep threshold, dB."), QStringLiteral("db"), QStringLiteral("10")},
                  {QStringLiteral("gain"), QStringLiteral("Gain in dB (default: automatic)."), QStringLiteral("db")},
                  {QStringLiteral("seconds"), QStringLiteral("Run time."), QStringLiteral("s"), QStringLiteral("20")},
                  {QStringLiteral("follow"), QStringLiteral("Follow calls of a P25 system.")},
                  {QStringLiteral("all"), QStringLiteral("Sweep with every dongle.")},
                  {QStringLiteral("no-identify"), QStringLiteral("Sweep only.")},
                  {QStringLiteral("simulate"), QStringLiteral("Simulated dongles."), QStringLiteral("n")},
                  {QStringLiteral("data-dir"), QStringLiteral("Data folder."), QStringLiteral("dir")}});
    p.process(app);
    if (p.isSet(QStringLiteral("data-dir")))
        qputenv("SDRINT_DATA_DIR", p.value(QStringLiteral("data-dir")).toUtf8());
    EngineOptions o;
    o.simulate = p.isSet(QStringLiteral("simulate"));
    o.simulatedDongles = p.value(QStringLiteral("simulate")).toInt();
    Engine e(o);
    radio::RadioManager* r = e.radio;
    if (p.isSet(QStringLiteral("gain"))) {
        auto c = r->config();
        c.gainTenths = int(p.value(QStringLiteral("gain")).toDouble() * 10);
        r->setConfig(c);
    }
    QObject::connect(r, &radio::RadioManager::event, [](const Event& ev) {
        std::printf("  EVENT %s | %s\n", qPrintable(ev.sourceId), qPrintable(ev.summary));
    });
    qint64 audio = 0;
    QObject::connect(r, &radio::RadioManager::signalAudio, [&](quint64, const QByteArray& b) { audio += b.size() / 2; });
    QElapsedTimer clock;
    clock.start();
    QObject::connect(e.deviceMonitor, &device::DeviceMonitor::scanned, &app, [&, done = false]() mutable {
        if (done)
            return;
        done = true;
        QTimer::singleShot(100, &app, [&] {
            for (const auto& d : e.controller->devices())
                std::printf("dongle %s | %s | %s %s\n", qPrintable(d.id), qPrintable(d.tuner), d.openable ? "ready" : "NOT USABLE", qPrintable(d.problem));
            for (const QString& f : p.value(QStringLiteral("tune")).split(QLatin1Char(','), Qt::SkipEmptyParts)) {
                const double hz = radio::parseFrequency(f);
                r->hits()->add(hz, radio::guessMode(hz), true);
                const quint64 id = r->open(hz, radio::guessMode(hz));
                r->setFollow(id, p.isSet(QStringLiteral("follow")));
                QObject::connect(r->decoder(id), &decode::Decoder::entries, [f](const QJsonArray& a) {
                    for (const QJsonValue& v : a) {
                        const QJsonObject x = v.toObject();
                        if (x["n"].toInt() <= 1)
                            std::printf("  [%s] %-12s %-6s %s\n", qPrintable(f), qPrintable(x["p"].toString()), qPrintable(x["k"].toString()),
                                        qPrintable(x["s"].toString().isEmpty() ? x["x"].toString().left(110) : x["s"].toString()));
                    }
                });
            }
            if (p.isSet(QStringLiteral("sweep"))) {
                radio::SweepConfig c;
                const QStringList ab = p.value(QStringLiteral("sweep")).split(QLatin1Char('-'));
                c.ranges = {{radio::parseFrequency(ab.value(0)), radio::parseFrequency(ab.value(1))}};
                c.thresholdDb = p.value(QStringLiteral("threshold")).toDouble();
                c.identify = !p.isSet(QStringLiteral("no-identify"));
                if (p.isSet(QStringLiteral("all"))) {
                    QStringList ids;
                    for (const auto& d : e.controller->devices())
                        ids << d.id;
                    r->chooseSweepDevices(ids);
                }
                QString err;
                if (!r->startSweep(c, &err))
                    std::printf("sweep: %s\n", qPrintable(err));
            }
        });
    });
    QTimer t;
    std::clock_t lastCpu = std::clock();
    QObject::connect(&t, &QTimer::timeout, [&] {
        const std::clock_t cpu = std::clock();
        std::printf("%5.1fs cpu %4.1f%%", clock.elapsed() / 1000.0, 100.0 * double(cpu - lastCpu) / CLOCKS_PER_SEC / 2);
        lastCpu = cpu;
        for (const quint64 id : r->openSignals()) {
            const auto st = r->status(id);
            std::printf(" | %.4f %s@%s snr %.1f%s %s %s", r->frequency(id) / 1e6, qPrintable(st.text), qPrintable(st.device.right(4)),
                        double(st.vfo.snrDb), st.vfo.open ? " OPEN" : "", qPrintable(r->modulation(id).name), qPrintable(r->decoder(id)->protocol())),
                std::printf("%s q=%d", r->decoder(id)->verified() ? " VERIFIED" : "", r->decoder(id)->statusJson().value(QStringLiteral("quality")).toInt(-1));
        }
        if (r->sweepWanted())
            std::printf(" | %s", qPrintable(r->sweepText()));
        std::printf(" | audio %.1fs\n", double(audio) / 32000);
        std::fflush(stdout);
    });
    t.start(2000);
    QTimer::singleShot(p.value(QStringLiteral("seconds")).toInt() * 1000, &app, [&] {
        std::printf("--- hits\n");
        auto hits = r->hits()->hits();
        std::sort(hits.begin(), hits.end(), [](const auto& a, const auto& b) { return a.freqHz < b.freqHz; });
        for (const radio::Hit& h : hits)
            if (h.service.isEmpty())
                std::printf("%10.4f  %6.1f kHz  snr %4.1f  %3d%%  %-12s %-18s conf %d tries %d%s\n", h.freqHz / 1e6, h.widthHz / 1e3, h.snrDb,
                            h.activePercent(), qPrintable(h.modulation), qPrintable(h.protocol), int(h.confidence), h.tries, h.listed() ? " LISTED" : "");
        e.shutdown();
        app.quit();
    });
    e.start();
    return app.exec();
}
