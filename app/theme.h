// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// The themes, Dark, Black (dark on pure black) and Light, and "System", which
// picks Dark or Light from the operating system's appearance setting and
// follows it when it changes.
// Every platform uses the Fusion style with sdrint's own palettes, so the
// application looks the same on Linux, Windows and macOS.
//
// Custom-drawn widgets (spectrum, waterfall, map, meters) read their colours
// from ThemeManager::colors() and repaint on ThemeManager::changed().
#pragma once

#include <QColor>
#include <QObject>
#include <QString>

namespace sdrint::ui {

enum class ThemeMode { System, Dark, Light, Black };

QString themeModeName(ThemeMode m);             // "system", "dark", "light", "black"
ThemeMode themeModeFromName(const QString& s);  // unknown -> System

struct ThemeColors {
    bool dark = true;
    QColor window, panel, panel2, border, text, muted;
    QColor accent, accentText;    // teal; text drawn on top of it
    QColor ok, warn, bad, info;
    // receivers
    QColor aprs, adsb, mesh, meshcore, tuner;
    // spectrum
    QColor plotBg, grid, gridText, trace, traceFill, peak, average, marker;
    QColor verify, verifyText;    // a signal the sweep is verifying: the loudest colour; text on top of it
    // map
    QColor mapWater, mapLand, mapLake, mapBorder, mapState, mapRoad, mapMajorRoad, mapLabel, mapTown, mapHalo;

    QColor source(const QString& sourceId) const;
};

class ThemeManager : public QObject {
    Q_OBJECT
public:
    // Call once after QApplication is created, before any window is shown.
    static ThemeManager* instance();

    ThemeMode mode() const { return m_mode; }
    void setMode(ThemeMode m);
    bool isDark() const { return m_colors.dark; }
    const ThemeColors& colors() const { return m_colors; }
    // Whether the OS is in dark mode (what "System" follows).
    bool systemIsDark() const;

signals:
    void changed();

private:
    explicit ThemeManager(QObject* parent = nullptr);
    void apply();

    ThemeMode m_mode = ThemeMode::System;
    ThemeColors m_colors;
    bool m_initialPaletteDark = false;   // Qt < 6.5: how the OS palette looked at start
};

inline const ThemeColors& theme() { return ThemeManager::instance()->colors(); }

} // namespace sdrint::ui
