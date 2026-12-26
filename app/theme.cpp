// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "theme.h"

#include "core/event.h"

#include <QApplication>
#include <QPalette>
#include <QStyle>
#include <QStyleFactory>
#include <QStyleHints>
#include <QtGlobal>

namespace sdrint::ui {

QString themeModeName(ThemeMode m)
{
    switch (m) {
    case ThemeMode::Dark: return QStringLiteral("dark");
    case ThemeMode::Light: return QStringLiteral("light");
    case ThemeMode::Black: return QStringLiteral("black");
    case ThemeMode::System: break;
    }
    return QStringLiteral("system");
}

ThemeMode themeModeFromName(const QString& s)
{
    if (s.compare(QLatin1String("dark"), Qt::CaseInsensitive) == 0)
        return ThemeMode::Dark;
    if (s.compare(QLatin1String("light"), Qt::CaseInsensitive) == 0)
        return ThemeMode::Light;
    if (s.compare(QLatin1String("black"), Qt::CaseInsensitive) == 0)
        return ThemeMode::Black;
    return ThemeMode::System;
}

QColor ThemeColors::source(const QString& id) const
{
    if (id == kSourceAprs)
        return aprs;
    if (id == kSourceAdsb)
        return adsb;
    if (id == kSourceMesh)
        return mesh;
    if (id == kSourceMeshcore)
        return meshcore;
    if (id == kSourceRadio)
        return tuner;
    if (id == kSourceIsm)
        return QColor(0xf0, 0xa0, 0x30);
    if (id == kSourceUat || id == kSourceVdl2)
        return adsb;
    if (id == QLatin1String("lora"))
        return mesh;
    if (id == kSourceVoice)
        return QColor(0x9a, 0x7a, 0xe0);
    return accent;
}

namespace {

ThemeColors darkColors()
{
    ThemeColors c;
    c.dark = true;
    c.window = QColor(0x0b, 0x12, 0x1c);
    c.panel = QColor(0x0f, 0x18, 0x24);
    c.panel2 = QColor(0x14, 0x20, 0x30);
    c.border = QColor(0x2a, 0x3d, 0x55);
    c.text = QColor(0xdb, 0xe6, 0xf2);
    c.muted = QColor(0x7f, 0x93, 0xaa);
    c.accent = QColor(0x22, 0xe3, 0xc9);
    c.accentText = QColor(0x04, 0x1a, 0x17);
    c.ok = QColor(0x5b, 0xe3, 0x7d);
    c.warn = QColor(0xff, 0xb5, 0x47);
    c.bad = QColor(0xff, 0x5a, 0x6a);
    c.info = QColor(0x38, 0xbd, 0xf8);
    c.aprs = QColor(0x22, 0xe3, 0xc9);
    c.adsb = QColor(0xff, 0xb5, 0x47);
    c.mesh = QColor(0xff, 0x3f, 0xb4);
    c.meshcore = QColor(0x3f, 0xd2, 0xff);
    c.tuner = QColor(0xa7, 0x8b, 0xfa);
    c.plotBg = QColor(0x07, 0x0c, 0x13);
    c.grid = QColor(0x1e, 0x2d, 0x40);
    c.gridText = QColor(0x7f, 0x93, 0xaa);
    c.trace = QColor(0x22, 0xe3, 0xc9);
    c.traceFill = QColor(0x22, 0xe3, 0xc9, 40);
    c.peak = QColor(0xff, 0x3f, 0xb4, 170);
    c.average = QColor(0xdb, 0xe6, 0xf2, 90);
    c.marker = QColor(0xff, 0xb5, 0x47);
    c.verify = QColor(0x39, 0xff, 0x14);
    c.verifyText = QColor(0x03, 0x14, 0x00);
    c.mapWater = QColor(0x07, 0x10, 0x1b);
    c.mapLand = QColor(0x13, 0x1d, 0x2a);
    c.mapLake = QColor(0x0a, 0x16, 0x24);
    c.mapBorder = QColor(0x5a, 0x6f, 0x88);
    c.mapState = QColor(0x33, 0x45, 0x5c);
    c.mapRoad = QColor(0x3a, 0x3a, 0x2c);
    c.mapMajorRoad = QColor(0x6b, 0x5a, 0x2e);
    c.mapLabel = QColor(0xb8, 0xc6, 0xd6);
    c.mapTown = QColor(0x8a, 0x9c, 0xb0);
    c.mapHalo = QColor(0x07, 0x0c, 0x13, 200);
    return c;
}

// Dark on pure black, with neutral greys: the same accents.
ThemeColors blackColors()
{
    ThemeColors c = darkColors();
    c.window = QColor(0x00, 0x00, 0x00);
    c.panel = QColor(0x0a, 0x0a, 0x0a);
    c.panel2 = QColor(0x14, 0x14, 0x14);
    c.border = QColor(0x2c, 0x2c, 0x2c);
    c.text = QColor(0xe8, 0xe8, 0xe8);
    c.muted = QColor(0x8e, 0x8e, 0x8e);
    c.plotBg = QColor(0x00, 0x00, 0x00);
    c.grid = QColor(0x1e, 0x1e, 0x1e);
    c.gridText = c.muted;
    c.average = QColor(0xe8, 0xe8, 0xe8, 90);
    c.mapWater = QColor(0x00, 0x00, 0x00);
    c.mapLand = QColor(0x0e, 0x0e, 0x0e);
    c.mapLake = QColor(0x05, 0x05, 0x05);
    c.mapBorder = QColor(0x60, 0x60, 0x60);
    c.mapState = QColor(0x30, 0x30, 0x30);
    c.mapLabel = QColor(0xc0, 0xc0, 0xc0);
    c.mapTown = QColor(0x90, 0x90, 0x90);
    c.mapHalo = QColor(0x00, 0x00, 0x00, 200);
    return c;
}

ThemeColors lightColors()
{
    ThemeColors c;
    c.dark = false;
    c.window = QColor(0xf3, 0xf5, 0xf8);
    c.panel = QColor(0xff, 0xff, 0xff);
    c.panel2 = QColor(0xea, 0xee, 0xf3);
    c.border = QColor(0xc9, 0xd2, 0xdd);
    c.text = QColor(0x17, 0x22, 0x2e);
    c.muted = QColor(0x5b, 0x6b, 0x7d);
    c.accent = QColor(0x0b, 0x8f, 0x7d);
    c.accentText = QColor(0xff, 0xff, 0xff);
    c.ok = QColor(0x1d, 0x9a, 0x45);
    c.warn = QColor(0xb8, 0x6e, 0x00);
    c.bad = QColor(0xd0, 0x2f, 0x40);
    c.info = QColor(0x0a, 0x7f, 0xc0);
    c.aprs = QColor(0x0b, 0x8f, 0x7d);
    c.adsb = QColor(0xc0, 0x6c, 0x00);
    c.mesh = QColor(0xc8, 0x16, 0x84);
    c.meshcore = QColor(0x0a, 0x84, 0xbb);
    c.tuner = QColor(0x6d, 0x4a, 0xd6);
    c.plotBg = QColor(0xff, 0xff, 0xff);
    c.grid = QColor(0xe0, 0xe6, 0xed);
    c.gridText = QColor(0x5b, 0x6b, 0x7d);
    c.trace = QColor(0x0b, 0x8f, 0x7d);
    c.traceFill = QColor(0x0b, 0x8f, 0x7d, 40);
    c.peak = QColor(0xc8, 0x16, 0x84, 170);
    c.average = QColor(0x17, 0x22, 0x2e, 90);
    c.verify = QColor(0x00, 0x7a, 0x1a);
    c.verifyText = QColor(0xff, 0xff, 0xff);
    c.marker = QColor(0xc0, 0x6c, 0x00);
    c.mapWater = QColor(0xc9, 0xdc, 0xee);
    c.mapLand = QColor(0xf4, 0xf2, 0xec);
    c.mapLake = QColor(0xc9, 0xdc, 0xee);
    c.mapBorder = QColor(0x8a, 0x7f, 0x95);
    c.mapState = QColor(0xc4, 0xbc, 0xcc);
    c.mapRoad = QColor(0xe8, 0xd9, 0xb0);
    c.mapMajorRoad = QColor(0xe0, 0xb8, 0x5c);
    c.mapLabel = QColor(0x2a, 0x33, 0x40);
    c.mapTown = QColor(0x55, 0x60, 0x6e);
    c.mapHalo = QColor(0xff, 0xff, 0xff, 210);
    return c;
}

QPalette paletteFor(const ThemeColors& c)
{
    QPalette p;
    p.setColor(QPalette::Window, c.window);
    p.setColor(QPalette::WindowText, c.text);
    p.setColor(QPalette::Base, c.panel);
    p.setColor(QPalette::AlternateBase, c.panel2);
    p.setColor(QPalette::ToolTipBase, c.panel2);
    p.setColor(QPalette::ToolTipText, c.text);
    p.setColor(QPalette::PlaceholderText, c.muted);
    p.setColor(QPalette::Text, c.text);
    p.setColor(QPalette::Button, c.panel2);
    p.setColor(QPalette::ButtonText, c.text);
    p.setColor(QPalette::BrightText, c.bad);
    p.setColor(QPalette::Light, c.dark ? c.border.lighter(130) : QColor(Qt::white));
    p.setColor(QPalette::Midlight, c.dark ? c.border : c.panel2);
    p.setColor(QPalette::Mid, c.border);
    p.setColor(QPalette::Dark, c.dark ? c.window.darker(150) : c.border.darker(120));
    p.setColor(QPalette::Shadow, QColor(0, 0, 0, c.dark ? 200 : 90));
    p.setColor(QPalette::Highlight, c.accent);
    p.setColor(QPalette::HighlightedText, c.accentText);
    p.setColor(QPalette::Link, c.accent);
    p.setColor(QPalette::LinkVisited, c.accent.darker(120));
    for (auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText}) {
        QColor dim = c.muted;
        dim.setAlpha(150);
        p.setColor(QPalette::Disabled, role, dim);
    }
    p.setColor(QPalette::Disabled, QPalette::Highlight, c.border);
    p.setColor(QPalette::Disabled, QPalette::Base, c.window);
    return p;
}

// A few things the palette cannot express: the navigation bar, "cards",
// banners and the primary / danger buttons. Widgets opt in with properties:
//   card="true", banner="bad|warn", role="primary|danger", muted="true".
QString styleSheetFor(const ThemeColors& c)
{
    auto n = [](const QColor& col) { return col.name(QColor::HexArgb); };
    QString s = QStringLiteral(R"(
QListWidget#nav { background: %1; border: none; border-right: 1px solid %3; outline: 0; padding: 6px 0; }
QListWidget#nav::item { padding: 9px 16px; margin: 1px 6px; border-radius: 6px; color: %4; }
QListWidget#nav::item:hover { background: %2; }
QListWidget#nav::item:selected { background: %2; color: %5; border-left: 3px solid %5; }
QFrame[card="true"] { background: %6; border: 1px solid %3; border-radius: 8px; }
QLabel[heading="true"] { font-weight: 600; font-size: 11pt; }
QLabel[muted="true"] { color: %4; }
QFrame[banner="bad"] { background: %7; border: 1px solid %8; border-radius: 8px; }
QFrame[banner="warn"] { background: %9; border: 1px solid %10; border-radius: 8px; }
QPushButton[role="primary"] { background: %5; color: %11; border: 1px solid %5; border-radius: 5px; padding: 5px 14px; font-weight: 600; }
QPushButton[role="primary"]:hover { background: %12; }
QPushButton[role="primary"]:disabled { background: %2; color: %4; border-color: %3; }
QPushButton[role="danger"] { color: %8; border: 1px solid %8; border-radius: 5px; padding: 5px 14px; background: transparent; }
QPushButton[role="danger"]:hover { background: %7; }
QPushButton[role="danger"]:disabled { color: %4; border-color: %3; }
QStatusBar { border-top: 1px solid %3; }
QSplitter::handle:hover { background: %2; border-radius: 4px; }
QToolTip { border: 1px solid %3; padding: 4px; }
)");
    QColor badBg = c.bad, warnBg = c.warn;
    badBg.setAlpha(c.dark ? 40 : 28);
    warnBg.setAlpha(c.dark ? 36 : 28);
    return s.arg(n(c.panel), n(c.panel2), n(c.border), n(c.muted), n(c.accent), n(c.panel), n(badBg), n(c.bad),
                 n(warnBg))
        .arg(n(c.warn), n(c.accentText), n(c.dark ? c.accent.lighter(115) : c.accent.darker(115)));
}

} // namespace

ThemeManager* ThemeManager::instance()
{
    static ThemeManager* m = new ThemeManager(qApp);
    return m;
}

ThemeManager::ThemeManager(QObject* parent) : QObject(parent)
{
    // Remember how the OS palette looks before ours replaces it (used to guess
    // the OS appearance on Qt versions that cannot ask for it).
    const QColor w = QApplication::palette().color(QPalette::Window);
    m_initialPaletteDark = w.lightness() < 128;
    QApplication::setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, [this] {
        if (m_mode == ThemeMode::System)
            apply();
    });
#endif
    apply();
}

bool ThemeManager::systemIsDark() const
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    const Qt::ColorScheme cs = QGuiApplication::styleHints()->colorScheme();
    if (cs == Qt::ColorScheme::Dark)
        return true;
    if (cs == Qt::ColorScheme::Light)
        return false;
#endif
    return m_initialPaletteDark;
}

void ThemeManager::setMode(ThemeMode m)
{
    if (m == m_mode)
        return;
    m_mode = m;
    apply();
}

void ThemeManager::apply()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    // Lets the OS draw matching window frames and title bars (Windows,
    // macOS). Unknown = follow the OS again.
    QGuiApplication::styleHints()->setColorScheme(m_mode == ThemeMode::Dark || m_mode == ThemeMode::Black ? Qt::ColorScheme::Dark
                                                  : m_mode == ThemeMode::Light ? Qt::ColorScheme::Light
                                                                               : Qt::ColorScheme::Unknown);
#endif
    const bool dark = m_mode == ThemeMode::Dark || (m_mode == ThemeMode::System && systemIsDark());
    m_colors = m_mode == ThemeMode::Black ? blackColors() : dark ? darkColors() : lightColors();
    QApplication::setPalette(paletteFor(m_colors));
    qApp->setStyleSheet(styleSheetFor(m_colors));
    emit changed();
}

} // namespace sdrint::ui
