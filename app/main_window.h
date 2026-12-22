// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// The window, in two columns. Left: Sweep, Contacts and Scanlist, and behind them a
// tab for every signal and receiver that was opened. Right: the map, which all
// of them share.
#pragma once

#include "core/event.h"
#include "radio/plan.h"

#include <QHash>
#include <QMainWindow>

class QActionGroup;
class QFrame;
class QLabel;
class QSlider;
class QSplitter;
class QTabWidget;
class QToolButton;

namespace sdrint::ui {

class AppContext;
class MapPage;
class TunerAudio;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(AppContext* ctx, QWidget* parent = nullptr);

    void openPage(const QString& id);   // sweep, contacts, scanlist, data, settings, aprs, adsb, mesh, meshcore
    void openSignal(double hz, radio::Mode mode);
    // show: its tab comes to the front; otherwise it is added behind the others
    quint64 openSignalTab(double hz, radio::Mode mode, bool show);
    void closeSignal(quint64 id);   // and its tab
    void openService(const QString& source);
    void restoreTabs();

protected:
    void closeEvent(QCloseEvent* e) override;

private:
    void buildMenus();
    void addFixed(const QString& id, const QString& title, QWidget* page);
    void closeTab(int index);
    void currentChanged(int index);
    void updateTabs();
    void updateStatus();
    void applyThemeFromSettings();
    void showEventDetail(const Event& e);
    void showOnMap(const QString& source, const QString& sourceId, double lat, double lon);
    void exportEvents();
    void openSettings();
    void openRadioSettings();
    void updateAlert();

    AppContext* m_ctx;
    QSplitter* m_split;
    QAction* m_showMap = nullptr;
    QTabWidget* m_tabs;
    QHash<QString, QWidget*> m_pages;
    MapPage* m_mapPage = nullptr;
    QWidget* m_settings = nullptr;
    TunerAudio* m_audio;
    QFrame* m_alert;
    QLabel *m_alertTitle, *m_alertText;
    QLabel *m_dongles, *m_simBadge, *m_playing;
    QToolButton* m_mute;
    QSlider* m_volume;
    QActionGroup* m_themeGroup = nullptr;
};

} // namespace sdrint::ui
