// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "main_window.h"

#include "app_context.h"
#include "device/dongle_label.h"
#include "audio/audio_output.h"
#include "core/app_paths.h"
#include "core/export.h"
#include "core/version.h"
#include "helpers.h"
#include "pages/data_page.h"
#include "pages/lora_page.h"
#include "pages/tuner_page.h"
#include "widgets/contact_dialog.h"
#include "pages/hits_page.h"
#include "pages/map_page.h"
#include "pages/scanlist_page.h"
#include "pages/service_tab.h"
#include "pages/settings_page.h"
#include "pages/signal_tab.h"
#include "pages/stations_page.h"
#include "radio_dialog.h"
#include "theme.h"
#include "widgets/event_dialog.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QFile>
#include <QFileDialog>
#include <QFrame>
#include <QLabel>
#include <QMenuBar>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QSaveFile>
#include <QSlider>
#include <QSplitter>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

namespace sdrint::ui {

namespace {
QIcon dot(const QColor& c)
{
    static QHash<QRgb, QIcon> cache;
    QIcon& i = cache[c.rgb()];
    if (i.isNull()) {
        QPixmap pm(20, 20);
        pm.setDevicePixelRatio(2);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        p.drawEllipse(QRectF(1, 1, 8, 8));
        p.end();
        i = QIcon(pm);
    }
    return i;
}
} // namespace

MainWindow::MainWindow(AppContext* ctx, QWidget* parent) : QMainWindow(parent), m_ctx(ctx)
{
    setWindowTitle(QStringLiteral("sdrint"));
    radio::RadioManager* r = ctx->engine()->radio;
    auto* central = new QWidget(this);
    auto* v = new QVBoxLayout(central);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);
    m_alert = new QFrame(central);
    auto* av = new QVBoxLayout(m_alert);
    m_alertTitle = heading(QString(), m_alert);
    m_alertText = new QLabel(m_alert);
    m_alertText->setWordWrap(true);
    av->addWidget(m_alertTitle);
    av->addWidget(m_alertText);
    m_alert->hide();
    v->addWidget(m_alert);
    m_split = new QSplitter(Qt::Horizontal, central);
    m_split->setChildrenCollapsible(false);
    m_tabs = new QTabWidget(m_split);
    m_tabs->setDocumentMode(true);
    m_tabs->setTabsClosable(true);
    m_tabs->setMovable(true);
    m_tabs->setUsesScrollButtons(true);
    m_tabs->setElideMode(Qt::ElideNone);
    m_mapPage = new MapPage(ctx, m_split);
    m_split->addWidget(m_tabs);
    m_split->addWidget(m_mapPage);
    m_split->setStretchFactor(0, 3);
    m_split->setStretchFactor(1, 2);
    v->addWidget(m_split, 1);
    setCentralWidget(central);

    auto* hits = new HitsPage(ctx, this);
    connect(hits, &HitsPage::openSignal, this, &MainWindow::openSignal);
    connect(hits, &HitsPage::openService, this, &MainWindow::openService);
    addFixed(QStringLiteral("sweep"), tr("Sweep"), hits);
    m_tuner = new TunerPage(ctx, this);
    connect(m_tuner, &TunerPage::openSignal, this, &MainWindow::openSignal);
    connect(m_tuner, &TunerPage::openCodecs, this, [this] {
        openSettings();
        static_cast<SettingsPage*>(m_settings)->showCodecs();
    });
    addFixed(QStringLiteral("tuner"), tr("Tuner"), m_tuner);
    auto* data = new DataPage(ctx, this);
    connect(data, &DataPage::openService, this, &MainWindow::openService);
    connect(data, &DataPage::eventActivated, this, &MainWindow::showEventDetail);
    connect(data, &DataPage::showOnMap, this, &MainWindow::showOnMap);
    addFixed(QStringLiteral("data"), tr("Data"), data);
    auto* lora = new LoraPage(ctx, this);
    connect(lora, &LoraPage::eventActivated, this, &MainWindow::showEventDetail);
    connect(lora, &LoraPage::showOnMap, this, &MainWindow::showOnMap);
    addFixed(QStringLiteral("lora"), tr("LoRa"), lora);
    auto* scan = new ScanlistPage(ctx, this);
    connect(scan, &ScanlistPage::openSignal, this, &MainWindow::openSignal);
    addFixed(QStringLiteral("scanlist"), tr("Scanlist"), scan);
    auto* stations = new StationsPage(ctx, this);
    connect(stations, &StationsPage::showOnMap, this, &MainWindow::showOnMap);
    connect(stations, &StationsPage::eventActivated, this, &MainWindow::showEventDetail);
    connect(stations, &StationsPage::showDetails, this, [this](const EntityState& e) {
        if (!m_contact) {   // one window for all of them
            m_contact = new ContactDialog(m_ctx, this);
            connect(m_contact, &ContactDialog::showOnMap, this, &MainWindow::showOnMap);
        }
        m_contact->showContact(e);
    });
    connect(stations, &StationsPage::showPackets, this, [this, data](const QString& source, const QString& id, const QString& name) {
        data->showStation(source, id, name);
        openPage(QStringLiteral("data"));
    });
    addFixed(QStringLiteral("contacts"), tr("Contacts"), stations);
    connect(m_tabs, &QTabWidget::tabCloseRequested, this, &MainWindow::closeTab);
    connect(m_tabs, &QTabWidget::currentChanged, this, &MainWindow::currentChanged);

    auto* gear = new QToolButton(m_tabs);
    gear->setText(QStringLiteral("⚙"));
    gear->setToolTip(tr("Settings"));
    gear->setAutoRaise(true);
    gear->setPopupMode(QToolButton::MenuButtonPopup);   // the arrow: Settings, Dongles
    {
        auto* m = new QMenu(gear);
        m->addAction(tr("&Settings…"), this, &MainWindow::openSettings);
        m->addAction(tr("&Dongles…"), this, &MainWindow::openRadioSettings);
        gear->setMenu(m);
    }
    connect(gear, &QToolButton::clicked, this, &MainWindow::openSettings);
    m_showMap = new QAction(tr("Show &map"), this);
    m_showMap->setCheckable(true);
    m_showMap->setShortcut(QKeySequence(Qt::Key_F9));
    auto* mapBtn = new QToolButton(m_tabs);
    mapBtn->setAutoRaise(true);
    mapBtn->setToolTip(tr("Show or hide the map (F9)"));
    connect(mapBtn, &QToolButton::clicked, m_showMap, &QAction::toggle);
    auto mapShown = [this, mapBtn](bool on) {
        m_mapPage->setVisible(on);
        mapBtn->setText(on ? tr("Hide map") : tr("Show map"));
    };
    connect(m_showMap, &QAction::toggled, this, mapShown);
    m_showMap->setChecked(AppPaths::settings()->value(QStringLiteral("window/map"), true).toBool());
    mapShown(m_showMap->isChecked());
    auto* corner = new QWidget(m_tabs);
    auto* ch = new QHBoxLayout(corner);
    ch->setContentsMargins(0, 0, 0, 0);
    ch->setSpacing(4);
    ch->addWidget(mapBtn);
    ch->addWidget(gear);
    m_tabs->setCornerWidget(corner, Qt::TopRightCorner);

    // ---- sound
    m_audio = new TunerAudio(this);
    connect(r, &radio::RadioManager::audio, this, [this](const QByteArray& pcm) { m_audio->push(pcm, radio::WideReceiver::kAudioRate); });
    m_dongles = new QLabel(this);
    m_dongles->setTextFormat(Qt::RichText);
    m_playing = mutedLabel(QString(), this);
    m_mute = new QToolButton(this);
    m_mute->setCheckable(true);
    m_mute->setAutoRaise(true);
    m_mute->setToolTip(tr("Sound on or off (Ctrl+M)"));
    m_mute->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_M));
    m_volume = new QSlider(Qt::Horizontal, this);
    m_volume->setRange(0, 150);
    m_volume->setFixedWidth(110);
    m_volume->setToolTip(tr("Volume"));
    m_simBadge = new QLabel(tr("SIMULATED"), this);
    m_simBadge->setVisible(ctx->simulated());
    m_dongles->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);   // never widens the window
    statusBar()->addWidget(m_dongles, 1);
    statusBar()->addPermanentWidget(m_simBadge);
    statusBar()->addPermanentWidget(m_playing);
    statusBar()->addPermanentWidget(m_mute);
    statusBar()->addPermanentWidget(m_volume);
    {
        auto s = AppPaths::settings();
        m_volume->setValue(s->value(QStringLiteral("audio/volume"), 80).toInt());
        m_mute->setChecked(s->value(QStringLiteral("audio/muted"), false).toBool());
    }
    auto sound = [this] {
        m_mute->setText(m_mute->isChecked() ? tr("Muted") : tr("Mute"));
        m_audio->setMuted(m_mute->isChecked());
        m_audio->setVolume(m_volume->value() / 100.0);
    };
    connect(m_mute, &QToolButton::toggled, this, sound);
    connect(m_volume, &QSlider::valueChanged, this, sound);
    sound();

    connect(ctx->engine()->controller, &MonitorController::changed, this, &MainWindow::updateStatus);
    connect(r, &radio::RadioManager::changed, this, &MainWindow::updateStatus);
    connect(ThemeManager::instance(), &ThemeManager::changed, this, &MainWindow::updateStatus);
    auto* t = new QTimer(this);
    connect(t, &QTimer::timeout, this, [this] {
        updateTabs();
        updateStatus();
    });
    t->start(500);

    buildMenus();
    connect(ctx, &AppContext::settingsApplied, this, &MainWindow::applyThemeFromSettings);
    applyThemeFromSettings();
    updateStatus();
    auto s = AppPaths::settings();
    if (!restoreGeometry(s->value(QStringLiteral("window/geometry")).toByteArray()))
        resize(1500, 880);
    if (!m_split->restoreState(s->value(QStringLiteral("window/split")).toByteArray()))
        m_split->setSizes({900, 600});
}

// ------------------------------------------------------------ tabs

void MainWindow::addFixed(const QString& id, const QString& title, QWidget* page)
{
    const int i = m_tabs->addTab(page, title);
    m_tabs->tabBar()->setTabButton(i, QTabBar::RightSide, nullptr);   // cannot be closed
    m_tabs->tabBar()->setTabButton(i, QTabBar::LeftSide, nullptr);
    m_pages.insert(id, page);
}

void MainWindow::openPage(const QString& id)
{
    if (id == QLatin1String("settings"))
        openSettings();
    else if (id == QLatin1String("log"))   // it was a tab of its own
        openPage(QStringLiteral("contacts"));
    else if (m_pages.contains(id))
        m_tabs->setCurrentWidget(m_pages.value(id));
    else if (allSourceIds().contains(id))
        openService(id);
}

void MainWindow::openSignal(double hz, radio::Mode mode)
{
    radio::RadioManager* r = m_ctx->engine()->radio;
    const quint64 hit = r->hits()->add(hz, mode, true);
    if (const radio::Hit* h = r->hits()->find(hit))
        hz = h->freqHz;
    const quint64 id = r->open(hz, mode);
    if (!id)
        return;
    for (int i = 0; i < m_tabs->count(); ++i) {
        auto* tab = qobject_cast<SignalTab*>(m_tabs->widget(i));
        if (tab && tab->id() == id) {
            m_tabs->setCurrentIndex(i);
            return;
        }
    }
    auto* tab = new SignalTab(m_ctx, id, this);
    connect(tab, &SignalTab::openSignal, this, &MainWindow::openSignal);
    connect(tab, &SignalTab::titleChanged, this, &MainWindow::updateTabs);
    connect(tab, &SignalTab::openCodecs, this, [this] {
        openSettings();
        static_cast<SettingsPage*>(m_settings)->showCodecs();
    });
    m_tabs->setCurrentIndex(m_tabs->addTab(tab, dot(tab->stateColor()), tab->title()));
}

void MainWindow::openService(const QString& source)
{
    for (int i = 0; i < m_tabs->count(); ++i) {
        auto* tab = qobject_cast<ServiceTab*>(m_tabs->widget(i));
        if (tab && tab->source() == source) {
            m_tabs->setCurrentIndex(i);
            return;
        }
    }
    auto* tab = new ServiceTab(m_ctx, source, this);
    connect(tab, &ServiceTab::showOnMap, this, &MainWindow::showOnMap);
    connect(tab, &ServiceTab::openSignal, this, &MainWindow::openSignal);
    connect(tab, &ServiceTab::eventActivated, this, &MainWindow::showEventDetail);
    m_tabs->setCurrentIndex(m_tabs->addTab(tab, dot(tab->stateColor()), tab->title()));
}

void MainWindow::closeTab(int i)
{
    QWidget* w = m_tabs->widget(i);
    if (!w || m_pages.values().contains(w))
        return;
    if (w == m_settings) {
        m_tabs->removeTab(i);   // kept: it may hold changes not applied yet
        w->hide();
        return;
    }
    auto* sig = qobject_cast<SignalTab*>(w);
    const quint64 id = sig ? sig->id() : 0;
    m_tabs->removeTab(i);
    delete w;   // before the signal it shows
    if (id)
        m_ctx->engine()->radio->close(id);
    // a receiver goes on collecting when its tab is closed; Stop is in the tab
}

void MainWindow::currentChanged(int i)
{
    if (auto* sig = qobject_cast<SignalTab*>(m_tabs->widget(i))) {
        m_ctx->engine()->radio->focus(sig->id());
        m_audio->clear();
    } else if (m_tabs->widget(i) == m_tuner && m_tuner->id()) {
        m_ctx->engine()->radio->focus(m_tuner->id());
        m_audio->clear();
    }
    updateStatus();
}

void MainWindow::updateTabs()
{
    for (int i = 0; i < m_tabs->count(); ++i) {
        QString title;
        QColor c;
        if (auto* s = qobject_cast<SignalTab*>(m_tabs->widget(i))) {
            title = s->title();
            c = s->stateColor();
        } else if (auto* v = qobject_cast<ServiceTab*>(m_tabs->widget(i))) {
            title = v->title();
            c = v->stateColor();
        } else {
            continue;
        }
        if (m_tabs->tabText(i) != title)
            m_tabs->setTabText(i, title);
        if (m_tabs->tabBar()->tabData(i).toUInt() != c.rgb()) {
            m_tabs->tabBar()->setTabData(i, c.rgb());
            m_tabs->setTabIcon(i, dot(c));
        }
    }
}

// The signals and receivers that were open the last time.
void MainWindow::restoreTabs()
{
    if (!m_ctx->settings().resumeLastMode)
        return;
    auto s = AppPaths::settings();
    for (const QString& t : s->value(QStringLiteral("window/tabs")).toStringList()) {
        const QString a = t.section(QLatin1Char('|'), 0, 0), b = t.section(QLatin1Char('|'), 1, 1), dev = t.section(QLatin1Char('|'), 2);
        if (a == QLatin1String("service"))
            openService(b);
        else if (const double hz = a.toDouble(); radio::validFrequency(hz))
            openSignal(hz, radio::modeFromName(b)), m_ctx->engine()->radio->chooseDevice(m_ctx->engine()->radio->focused(), dev);
    }
    m_tabs->setCurrentIndex(0);
}

void MainWindow::openSettings()
{
    if (!m_settings)
        m_settings = new SettingsPage(m_ctx, this);
    int i = m_tabs->indexOf(m_settings);
    if (i < 0)
        i = m_tabs->addTab(m_settings, tr("Settings"));
    m_tabs->setCurrentIndex(i);
}

void MainWindow::openRadioSettings()
{
    RadioDialog d(m_ctx, this);
    d.exec();
}

// ------------------------------------------------------------ menus

void MainWindow::buildMenus()
{
    QMenu* file = menuBar()->addMenu(tr("&File"));
    file->addAction(tr("&Export events…"), this, &MainWindow::exportEvents);
    file->addSeparator();
    QAction* quit = file->addAction(tr("&Quit"), this, &QWidget::close);
    quit->setShortcut(QKeySequence::Quit);
    quit->setMenuRole(QAction::QuitRole);

    QMenu* receivers = menuBar()->addMenu(tr("&Receivers"));
    for (const QString& src : allSourceIds())
        receivers->addAction(sourceName(src), this, [this, src] { openService(src); });
    receivers->addSeparator();
    receivers->addAction(tr("Start all"), m_ctx->engine()->controller, &MonitorController::startAll);
    receivers->addAction(tr("Stop all"), m_ctx->engine()->controller, &MonitorController::stopAll);

    QMenu* view = menuBar()->addMenu(tr("&View"));
    const std::pair<QString, QString> pages[] = {{QStringLiteral("sweep"), tr("&Sweep")}, {QStringLiteral("tuner"), tr("&Tuner")}, {QStringLiteral("data"), tr("&Data")}, {QStringLiteral("lora"), tr("&LoRa")}, {QStringLiteral("scanlist"), tr("Sc&anlist")}, {QStringLiteral("contacts"), tr("&Contacts")}};
    int key = Qt::Key_1;
    for (const auto& [id, title] : pages) {
        QAction* a = view->addAction(title, this, [this, p = id] { openPage(p); });
        a->setShortcut(QKeySequence(Qt::CTRL | Qt::Key(key++)));
    }
    QAction* next = view->addAction(tr("&Next tab"), this, [this] { m_tabs->setCurrentIndex((m_tabs->currentIndex() + 1) % m_tabs->count()); });
    next->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Tab));
    QAction* shut = view->addAction(tr("Close &tab"), this, [this] { closeTab(m_tabs->currentIndex()); });
    shut->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_W));
    view->addSeparator();
    view->addAction(m_showMap);
    QMenu* themeMenu = view->addMenu(tr("&Theme"));
    m_themeGroup = new QActionGroup(this);
    for (auto [mode, label] : {std::pair{ThemeMode::System, tr("&System")}, std::pair{ThemeMode::Dark, tr("&Dark")},
                               std::pair{ThemeMode::Black, tr("&Black")}, std::pair{ThemeMode::Light, tr("&Light")}}) {
        QAction* a = themeMenu->addAction(label);
        a->setCheckable(true);
        a->setData(themeModeName(mode));
        m_themeGroup->addAction(a);
        connect(a, &QAction::triggered, this, [this, mode] {
            m_ctx->settings().theme = themeModeName(mode);
            m_ctx->settingsChanged();
        });
    }
    QAction* full = view->addAction(tr("&Full screen"), this, [this] {
        setWindowState(windowState() ^ Qt::WindowFullScreen);
    });
    full->setShortcut(QKeySequence::FullScreen);

    QMenu* settings = menuBar()->addMenu(tr("&Settings"));
    QAction* prefs = settings->addAction(tr("&Settings…"), this, &MainWindow::openSettings);
    prefs->setShortcut(QKeySequence::Preferences);
    prefs->setMenuRole(QAction::PreferencesRole);
    settings->addAction(tr("&Dongles…"), this, &MainWindow::openRadioSettings);

    QMenu* help = menuBar()->addMenu(tr("&Help"));
    QAction* about = help->addAction(tr("&About sdrint"), this, [this] {
        QMessageBox::about(this, tr("About sdrint"),
                           tr("<h3>sdrint %1</h3>"
                              "<p>Finds, identifies and decodes radio signals with RTL-SDR dongles.</p>"
                              "<p>Receive only. Works completely offline.</p>"
                              "<p>Data folder:<br><code>%2</code></p>"
                              "<p>License: GPL-3.0-or-later. See THIRD_PARTY_NOTICES for the libraries and data used.</p>")
                               .arg(QString::fromLatin1(appVersion()), AppPaths::dataDir().toHtmlEscaped()));
    });
    about->setMenuRole(QAction::AboutRole);
    QAction* aboutQt = help->addAction(tr("About &Qt"), qApp, &QApplication::aboutQt);
    aboutQt->setMenuRole(QAction::AboutQtRole);
}

void MainWindow::applyThemeFromSettings()
{
    const ThemeMode mode = themeModeFromName(m_ctx->settings().theme);
    ThemeManager::instance()->setMode(mode);
    if (m_themeGroup)
        for (QAction* a : m_themeGroup->actions())
            a->setChecked(a->data().toString() == themeModeName(mode));
}

// ------------------------------------------------------------ status

void MainWindow::updateStatus()
{
    Engine* e = m_ctx->engine();
    const ThemeColors& c = theme();
    QStringList parts;
    const QList<device::DongleInfo> devs = e->controller->devices();
    const QHash<QString, QString> labels = device::dongleLabels(devs);
    for (const device::DongleInfo& d : devs) {
        const QString owner = e->arbiter->ownerOfDevice(d.id), use = e->radio->deviceUse(d.id);
        QString what = !d.openable ? tr("problem") : !use.isEmpty() ? use : owner.isEmpty() ? tr("free") : owner;
        const QColor col = !d.openable ? c.bad : what == tr("free") ? c.muted : c.ok;
        parts << QStringLiteral("<span style='color:%1'>●</span> <b>%2</b> %3")
                     .arg(col.name(), labels.value(d.id).toHtmlEscaped(), what.toHtmlEscaped());
    }
    const QString text = parts.isEmpty() ? (e->deviceMonitor->hasScanned() ? tr("No dongle") : tr("Looking for dongles…"))
                                         : parts.join(QStringLiteral(" &nbsp; &nbsp; "));
    if (m_dongles->text() != text)
        m_dongles->setText(text);
    const double hz = e->radio->heardFrequency();
    const QString playing = m_audio->problem().isEmpty() ? (hz > 0 ? tr("Sound: %1").arg(hz / 1e6, 0, 'f', 4) : QString()) : m_audio->problem();
    if (m_playing->text() != playing)
        m_playing->setText(playing);
    setStyleSheetIfChanged(m_simBadge, QStringLiteral("color: %1; font-weight: 600; padding: 0 8px;").arg(c.warn.name()));
    updateAlert();
}

void MainWindow::updateAlert()
{
    Engine* e = m_ctx->engine();
    const QList<device::DongleInfo> dongles = e->controller->devices();
    QStringList lines;
    QString title;
    int usable = 0, bad = 0;
    for (const auto& d : dongles) {
        usable += d.openable;
        if (!d.openable || !d.warning.isEmpty()) {
            ++bad;
            lines << QStringLiteral("%1: %2").arg(d.displayName(), d.problem.isEmpty() ? d.warning : d.problem);
        }
    }
    if (!e->deviceMonitor->hasScanned()) {
        lines.clear();
    } else if (dongles.isEmpty()) {
        title = tr("No SDR found");
        lines << tr("Plug an RTL-SDR (RTL2832U) dongle into a USB port. It is picked up within a few seconds; no restart is needed.");
#if defined(Q_OS_WIN)
        lines << tr("On Windows the dongle needs the WinUSB driver: install it once with Zadig "
                    "(Options → List All Devices, choose “Bulk-In, Interface (Interface 0)”, WinUSB).");
#endif
    } else if (usable == 0) {
        title = dongles.size() == 1 ? tr("The SDR cannot be used") : tr("None of the SDRs can be used");
    } else if (bad) {
        title = bad == 1 ? tr("An SDR has a problem") : tr("%1 SDRs have problems").arg(bad);
    }
    m_alert->setVisible(!title.isEmpty());
    if (!title.isEmpty()) {
        setStyleProperty(m_alert, "banner", usable > 0 ? QStringLiteral("warn") : QStringLiteral("bad"));
        m_alertTitle->setText(title);
        m_alertText->setText(lines.join(QLatin1Char('\n')));
    }
}

void MainWindow::showEventDetail(const Event& e)
{
    auto* d = new EventDialog(e, this);
    connect(d, &EventDialog::showOnMap, this, &MainWindow::showOnMap);
    d->show();
}

void MainWindow::showOnMap(const QString& source, const QString& sourceId, double lat, double lon)
{
    m_showMap->setChecked(true);
    m_mapPage->focusOn(source, sourceId, lat, lon);
}

void MainWindow::exportEvents()
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    QString selected;
    const QString path = QFileDialog::getSaveFileName(this, tr("Export events"), dir + QStringLiteral("/sdrint-events.csv"),
                                                      tr("CSV (*.csv);;JSON Lines (*.jsonl)"), &selected);
    if (path.isEmpty())
        return;
    const bool jsonl = path.endsWith(QLatin1String(".jsonl"), Qt::CaseInsensitive) || selected.contains(QLatin1String("jsonl"));
    EventFilter f;
    f.limit = 10000000;
    DatabaseService* db = m_ctx->engine()->db;
    const int id = db->requestEvents(f);
    auto conn = std::make_shared<QMetaObject::Connection>();
    *conn = connect(db, &DatabaseService::eventsResult, this, [this, id, path, jsonl, conn](int rid, const QList<Event>& events) {
        if (rid != id)
            return;
        disconnect(*conn);
        QSaveFile out(path);
        bool ok = out.open(QIODevice::WriteOnly);
        ok = ok && (jsonl ? writeJsonLines(out, events) : writeCsv(out, events));
        ok = ok && out.commit();
        if (ok)
            statusBar()->showMessage(tr("Exported %1 events to %2").arg(events.size()).arg(path), 8000);
        else
            QMessageBox::warning(this, tr("Export events"), tr("Could not write %1: %2").arg(path, out.errorString()));
    });
}

void MainWindow::closeEvent(QCloseEvent* e)
{
    auto s = AppPaths::settings();
    s->setValue(QStringLiteral("window/geometry"), saveGeometry());
    s->setValue(QStringLiteral("window/split"), m_split->saveState());
    s->setValue(QStringLiteral("window/map"), m_showMap->isChecked());
    s->setValue(QStringLiteral("audio/volume"), m_volume->value());
    s->setValue(QStringLiteral("audio/muted"), m_mute->isChecked());
    QStringList tabs;
    radio::RadioManager* r = m_ctx->engine()->radio;
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (auto* sig = qobject_cast<SignalTab*>(m_tabs->widget(i)))
            tabs << QStringLiteral("%1|%2|%3").arg(r->frequency(sig->id()), 0, 'f', 0).arg(radio::modeName(r->mode(sig->id())), r->chosenDevice(sig->id()));
        else if (auto* sv = qobject_cast<ServiceTab*>(m_tabs->widget(i)))
            tabs << QStringLiteral("service|") + sv->source();
    }
    s->setValue(QStringLiteral("window/tabs"), tabs);
    s.reset();
    m_ctx->shutdown();
    e->accept();
}

} // namespace sdrint::ui
