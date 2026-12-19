// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "core/app_paths.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

namespace sdrint {

namespace {
QString& overrideDir()
{
    static QString dir;
    return dir;
}
} // namespace

void AppPaths::setOverrideDir(const QString& dir) { overrideDir() = dir; }

bool AppPaths::isPortable()
{
    if (!QCoreApplication::instance())
        return false;
    return QFileInfo::exists(QCoreApplication::applicationDirPath() + QStringLiteral("/portable.txt"));
}

QString AppPaths::dataDir()
{
    QString dir;
    if (!overrideDir().isEmpty())
        dir = overrideDir();
    else if (qEnvironmentVariableIsSet("SDRINT_DATA_DIR"))   // the tests: never the real folder
        dir = qEnvironmentVariable("SDRINT_DATA_DIR");
    else if (isPortable())
        dir = QCoreApplication::applicationDirPath();
    else
        dir = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
              + QStringLiteral("/sdrint");
    QDir().mkpath(dir);
    return QDir::cleanPath(dir);
}

QString AppPaths::settingsFile() { return dataDir() + QStringLiteral("/sdrint.ini"); }

QString AppPaths::databaseFile() { return dataDir() + QStringLiteral("/sdrint.sqlite"); }

std::unique_ptr<QSettings> AppPaths::settings()
{
    return std::make_unique<QSettings>(settingsFile(), QSettings::IniFormat);
}

} // namespace sdrint
