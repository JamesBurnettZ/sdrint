// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#pragma once

#include <QSettings>
#include <QString>
#include <memory>

namespace sdrint {

// Where sdrint keeps its settings file and database:
//  - --data-dir, or $SDRINT_DATA_DIR (the tests);
//  - portable mode (a file "portable.txt" next to the executable): the
//    executable's folder;
//  - otherwise the per-user data folder of the OS:
//    Linux   ~/.local/share/sdrint
//    Windows %LOCALAPPDATA%\sdrint
//    macOS   ~/Library/Application Support/sdrint
class AppPaths {
public:
    static void setOverrideDir(const QString& dir);
    static bool isPortable();
    static QString dataDir();
    static QString settingsFile();
    static QString databaseFile();
    static std::unique_ptr<QSettings> settings();
};

} // namespace sdrint
