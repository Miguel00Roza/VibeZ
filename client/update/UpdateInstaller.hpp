#pragma once

#include <QString>

namespace vibez::update {

// Updates are only offered by the installed build: running the installer from a
// development tree would replace nothing and delete the build's own files.
// VIBEZ_ALLOW_DEV_UPDATE=1 bypasses the check for manual end-to-end tests.
[[nodiscard]] bool IsInstalledBuild();

[[nodiscard]] QString ApplicationDirectory();
[[nodiscard]] QString UpdatesDirectory();

// Stages the installer and VibeZUpdater.exe in %LOCALAPPDATA%/VibeZ/updates and
// starts the helper detached. The caller must quit the application afterwards;
// the helper waits for this process to exit before running the installer.
[[nodiscard]] bool LaunchUpdater(const QString& installerPath,
                                 const QString& version,
                                 QString& error);

} // namespace vibez::update
