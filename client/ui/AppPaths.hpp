#pragma once

#include <QDir>
#include <QString>
#include <QtGlobal>

namespace vibez::ui {

// The client keeps everything under %APPDATA%\VibeZ so the settings, logs and
// crash dumps are easy to find and to attach to a bug report.
inline QString AppDataDirectory() {
    const QString appData = qEnvironmentVariable("APPDATA");
    const QString base = appData.isEmpty() ? QDir::homePath() : appData;
    return QDir(base).filePath(QStringLiteral("VibeZ"));
}

inline QString SettingsFilePath() { return QDir(AppDataDirectory()).filePath(QStringLiteral("VibeZ.ini")); }

inline QString LogDirectory() { return QDir(AppDataDirectory()).filePath(QStringLiteral("logs")); }

inline QString LogFilePath() { return QDir(LogDirectory()).filePath(QStringLiteral("vibez-client.log")); }

} // namespace vibez::ui
