#include "client/update/UpdateInstaller.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>

namespace vibez::update {
namespace {

QString DefaultUpdatesDirectory() {
    // Keep the cache beside the settings (%APPDATA%\VibeZ) instead of relying on
    // QStandardPaths, which would append the organization *and* the application
    // name on Windows and produce ...\VibeZ\VibeZ\updates.
    const QString localAppData = qEnvironmentVariable("LOCALAPPDATA");
    const QString base = localAppData.isEmpty()
        ? QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)
        : QDir(localAppData).filePath(QStringLiteral("VibeZ"));
    return QDir(base).filePath(QStringLiteral("updates"));
}

bool CopyIfNeeded(const QString& source, const QString& destination, QString& error) {
    if (QFileInfo::exists(destination)) QFile::remove(destination);
    if (!QFile::copy(source, destination)) {
        error = QStringLiteral("não foi possível copiar %1").arg(QFileInfo(source).fileName());
        return false;
    }
    return true;
}

} // namespace

bool IsInstalledBuild() {
    if (qEnvironmentVariableIsSet("VIBEZ_ALLOW_DEV_UPDATE")) return true;
    return QFileInfo::exists(
        QDir(ApplicationDirectory()).filePath(QStringLiteral("unins000.exe")));
}

QString ApplicationDirectory() { return QCoreApplication::applicationDirPath(); }

QString UpdatesDirectory() { return DefaultUpdatesDirectory(); }

bool LaunchUpdater(const QString& installerPath,
                   const QString& version,
                   QString& error) {
    error.clear();
    const QString appDirectory = ApplicationDirectory();
    const QString helper = QDir(appDirectory).filePath(QStringLiteral("VibeZUpdater.exe"));
    if (!QFileInfo::exists(helper)) {
        error = QStringLiteral("VibeZUpdater.exe não encontrado ao lado do VibeZ.exe");
        return false;
    }
    if (!QFileInfo::exists(installerPath)) {
        error = QStringLiteral("instalador baixado não encontrado");
        return false;
    }

    const QString directory = QDir(UpdatesDirectory()).filePath(version);
    if (!QDir().mkpath(directory)) {
        error = QStringLiteral("não foi possível criar a pasta de atualização");
        return false;
    }

    const QString stagedInstaller =
        QDir(directory).filePath(QFileInfo(installerPath).fileName());
    if (QFileInfo(installerPath).absoluteFilePath() != QFileInfo(stagedInstaller).absoluteFilePath()) {
        if (!CopyIfNeeded(installerPath, stagedInstaller, error)) return false;
    }
    const QString stagedHelper = QDir(directory).filePath(QStringLiteral("VibeZUpdater.exe"));
    if (!CopyIfNeeded(helper, stagedHelper, error)) return false;

    const QString logPath = QDir(directory).filePath(QStringLiteral("update.log"));
    QFile::remove(logPath);

    QStringList arguments{
        QStringLiteral("--parent-pid"), QString::number(QCoreApplication::applicationPid()),
        QStringLiteral("--installer"), stagedInstaller,
        QStringLiteral("--app-dir"), appDirectory,
        QStringLiteral("--log"), logPath,
    };

    if (!QProcess::startDetached(stagedHelper, arguments, directory)) {
        error = QStringLiteral("não foi possível iniciar o atualizador");
        return false;
    }
    return true;
}

} // namespace vibez::update
