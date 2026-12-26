// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// sdrint: desktop entry point.
#include "app_context.h"
#include "core/app_paths.h"
#include "core/version.h"
#include "main_window.h"
#include "services/airports.h"
#include "theme.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QDate>
#include <QFile>
#include <QIcon>
#include <QTimer>

#include <algorithm>
#include <memory>
#include <cstdio>

using namespace sdrint;

namespace {

// Maintainers: rebuild resources/airports/airports.json from OurAirports'
// airports.csv and runways.csv (https://ourairports.com/data/).
int makeAirports(const QString& dir)
{
    QFile a(dir + QStringLiteral("/airports.csv")), r(dir + QStringLiteral("/runways.csv"));
    if (!a.open(QIODevice::ReadOnly) || !r.open(QIODevice::ReadOnly)) {
        std::fprintf(stderr, "Need airports.csv and runways.csv in %s (from https://ourairports.com/data/).\n", qPrintable(dir));
        return 1;
    }
    services::AirportsData d;
    QString err;
    if (!services::buildAirports(a.readAll(), r.readAll(), QDate::currentDate().toString(Qt::ISODate), &d, &err)) {
        std::fprintf(stderr, "%s\n", qPrintable(err));
        return 1;
    }
    QFile out(dir + QStringLiteral("/airports.json"));
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate) || out.write(d.json) != d.json.size()) {
        std::fprintf(stderr, "Cannot write %s\n", qPrintable(out.fileName()));
        return 1;
    }
    std::printf("%d airfields (%d large, %d medium civil, %d military) -> %s\n", d.total, d.large, d.medium, d.military,
                qPrintable(out.fileName()));
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("sdrint"));
    QApplication::setApplicationDisplayName(QStringLiteral("sdrint"));
    QApplication::setApplicationVersion(QString::fromLatin1(appVersion()));
    QApplication::setOrganizationName(QStringLiteral("sdrint"));
    QGuiApplication::setDesktopFileName(QStringLiteral("sdrint"));

    QIcon icon;
    for (int s : {32, 128, 256})
        icon.addFile(QStringLiteral(":/icons/sdrint-%1.png").arg(s), QSize(s, s));
    QApplication::setWindowIcon(icon);

    QCommandLineParser p;
    p.setApplicationDescription(QStringLiteral("APRS, ADS-B, Meshtastic and MeshCore receiver for RTL-SDR dongles"));
    p.addHelpOption();
    p.addVersionOption();
    QCommandLineOption simulate(QStringLiteral("simulate"), QStringLiteral("Use simulated dongles and traffic (no hardware needed)."));
    QCommandLineOption dongles(QStringLiteral("dongles"), QStringLiteral("Number of simulated dongles (with --simulate)."),
                               QStringLiteral("n"), QStringLiteral("1"));
    QCommandLineOption dataDir(QStringLiteral("data-dir"), QStringLiteral("Keep settings and the database in this folder."),
                               QStringLiteral("dir"));
    // For documentation and checks: render the window to a PNG after a few
    // seconds and quit (works with QT_QPA_PLATFORM=offscreen).
    QCommandLineOption shot(QStringLiteral("screenshot"), QStringLiteral("Save a screenshot of the window and quit."),
                            QStringLiteral("file.png"));
    QCommandLineOption page(QStringLiteral("page"), QStringLiteral("Page to open (sweep, tuner, data, scanlist, contacts, settings, aprs, adsb, ...)."),
                            QStringLiteral("page"));
    QCommandLineOption themeOpt(QStringLiteral("theme"), QStringLiteral("Theme for this run: system, dark, black or light."),
                                QStringLiteral("theme"));
    QCommandLineOption airports(QStringLiteral("make-airports"),
                                QStringLiteral("Convert OurAirports' airports.csv and runways.csv in <dir> to airports.json and exit."),
                                QStringLiteral("dir"));
    shot.setFlags(QCommandLineOption::HiddenFromHelp);
    airports.setFlags(QCommandLineOption::HiddenFromHelp);
    QCommandLineOption tune(QStringLiteral("tune"), QStringLiteral("Open these frequencies (MHz, separated by commas)."),
                            QStringLiteral("list"));
    QCommandLineOption sweep(QStringLiteral("sweep"), QStringLiteral("Sweep this range (MHz, e.g. 450-470)."), QStringLiteral("range"));
    p.addOptions({tune, sweep, simulate, dongles, dataDir, shot, page, themeOpt, airports});
    p.process(app);
    if (p.isSet(airports))
        return makeAirports(p.value(airports));
    if (p.isSet(dataDir))
        AppPaths::setOverrideDir(p.value(dataDir));

    ui::ThemeManager::instance();   // Fusion style + palette before any widget exists

    EngineOptions opts;
    opts.simulate = p.isSet(simulate);
    opts.simulatedDongles = std::clamp(p.value(dongles).toInt(), 1, 8);
    ui::AppContext ctx(opts);
    if (p.isSet(themeOpt))
        ctx.settings().theme = ui::themeModeName(ui::themeModeFromName(p.value(themeOpt)));
    ui::MainWindow w(&ctx);
    w.restoreTabs();
    for (const QString& f : p.value(tune).split(QLatin1Char(','), Qt::SkipEmptyParts))
        if (const double hz = radio::parseFrequency(f); hz > 0)
            w.openSignal(hz, radio::guessMode(hz));
    if (p.isSet(sweep)) {
        // once the dongles are known
        QObject::connect(ctx.engine()->deviceMonitor, &device::DeviceMonitor::scanned, &w, [&ctx, range = p.value(sweep), done = false]() mutable {
            if (done)
                return;
            done = true;
            radio::SweepConfig c = ctx.engine()->radio->sweepConfig();
            c.ranges = {{radio::parseFrequency(range.section(QLatin1Char('-'), 0, 0)), radio::parseFrequency(range.section(QLatin1Char('-'), 1))}};
            QString err;
            if (!ctx.engine()->radio->startSweep(c, &err))
                std::fprintf(stderr, "%s\n", qPrintable(err));
        }, Qt::QueuedConnection);
    }
    if (p.isSet(page))
        w.openPage(p.value(page));
    w.show();
    ctx.start();
    if (p.isSet(shot)) {
        const QString file = p.value(shot);
        // start the receivers once the first dongle scan is done (real dongles are probed first)
        auto conn = std::make_shared<QMetaObject::Connection>();
        const bool lora = p.value(page) == QLatin1String("lora");
        *conn = QObject::connect(ctx.engine()->deviceMonitor, &device::DeviceMonitor::scanned, &ctx, [&ctx, conn, lora] {
            QObject::disconnect(*conn);
            if (ctx.simulated() && lora)   // the LoRa tab alone, on its own dongle
                ctx.engine()->controller->monitor(QStringLiteral("lora"));
            else if (ctx.simulated())
                ctx.engine()->controller->startAll();
        }, Qt::QueuedConnection);   // after the controller has received the dongle list
        const int delayMs = qEnvironmentVariableIntValue("SDRINT_SCREENSHOT_MS") > 0
                                ? qEnvironmentVariableIntValue("SDRINT_SCREENSHOT_MS")
                                : 9000;
        QTimer::singleShot(delayMs, &w, [&w, file] {
            w.grab().save(file);
            w.close();
        });
    }
    return app.exec();
}
