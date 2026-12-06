#include "client/ui/SettingsStore.hpp"

#include <QDir>
#include <QColor>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QtGlobal>

#include <algorithm>

namespace vibez::ui {
namespace {

constexpr int kDefaultPort = 28765;

int ClampInt(const int value, const int minimum, const int maximum, const int fallback) {
    if (value < minimum || value > maximum) return fallback;
    return value;
}

int ClampVolume(const QJsonValue& value) {
    return ClampInt(value.toInt(100), 0, 150, 100);
}

} // namespace

QString AppSettings::FilePath() {
    const QString appData = qEnvironmentVariable("APPDATA");
    const QString base = appData.isEmpty() ? QDir::homePath() : appData;
    return QDir(base).filePath(QStringLiteral("VibeZ/VibeZ.ini"));
}

AppSettings AppSettings::Load() { return LoadFrom(FilePath()); }

AppSettings AppSettings::LoadFrom(const QString& path) {
    AppSettings settings;
    if (path.isEmpty()) return settings;

    QSettings ini(path, QSettings::IniFormat);

    ini.beginGroup(QStringLiteral("audio"));
    settings.audio.captureDeviceId = ini.value(QStringLiteral("captureDeviceId")).toString();
    settings.audio.captureDeviceName = ini.value(QStringLiteral("captureDeviceName")).toString();
    settings.audio.playbackDeviceId = ini.value(QStringLiteral("playbackDeviceId")).toString();
    settings.audio.playbackDeviceName = ini.value(QStringLiteral("playbackDeviceName")).toString();
    settings.audio.microphoneGain =
        std::clamp(ini.value(QStringLiteral("microphoneGain"), 1.0).toFloat(), 0.0F, 2.0F);
    settings.audio.masterVolume =
        ClampInt(ini.value(QStringLiteral("masterVolume"), 100).toInt(), 0, 100, 100);
    settings.audio.shareSystemAudio =
        ini.value(QStringLiteral("shareSystemAudio"), true).toBool();
    settings.audio.echoCancellation =
        ini.value(QStringLiteral("echoCancellation"), true).toBool();
    settings.audio.noiseSuppression =
        ini.value(QStringLiteral("noiseSuppression"), true).toBool();
    settings.audio.automaticGain =
        ini.value(QStringLiteral("automaticGain"), true).toBool();
    settings.audio.voiceActivity =
        ini.value(QStringLiteral("voiceActivity"), true).toBool();
    settings.audio.voiceActivityThresholdDb =
        ClampInt(ini.value(QStringLiteral("voiceActivityThresholdDb"), -45).toInt(), -60, -6, -45);
    settings.audio.noiseSuppressionLevel =
        ClampInt(ini.value(QStringLiteral("noiseSuppressionLevel"), -25).toInt(), -60, -6, -25);
    ini.endGroup();

    ini.beginGroup(QStringLiteral("identity"));
    const QString nickname = ini.value(QStringLiteral("nickname")).toString().trimmed();
    if (!nickname.isEmpty() && nickname.toUtf8().size() <= 32) settings.identity.nickname = nickname;
    const QString host = ini.value(QStringLiteral("host")).toString().trimmed();
    if (!host.isEmpty()) settings.identity.host = host;
    const int port = ini.value(QStringLiteral("port"), kDefaultPort).toInt();
    if (port >= 1 && port <= 65535) settings.identity.port = static_cast<quint16>(port);
    ini.endGroup();

    ini.beginGroup(QStringLiteral("video"));
    settings.video.fps = ClampInt(ini.value(QStringLiteral("fps"), 10).toInt(), 1, 60, 10);
    settings.video.jpegQuality = ClampInt(ini.value(QStringLiteral("jpegQuality"), 55).toInt(), 10, 95, 55);
    settings.video.maxWidth = ClampInt(ini.value(QStringLiteral("maxWidth"), 960).toInt(), 320, 3840, 960);
    settings.video.bitrateMbps = ClampInt(ini.value(QStringLiteral("bitrateMbps"), 8).toInt(), 1, 50, 8);
    settings.video.preferH264 = ini.value(QStringLiteral("preferH264"), true).toBool();
    settings.video.captureCursor = ini.value(QStringLiteral("captureCursor"), true).toBool();
    settings.video.captureGpu = ini.value(QStringLiteral("captureGpu"), true).toBool();
    ini.endGroup();

    ini.beginGroup(QStringLiteral("network"));
    settings.network.forceTcpMedia = ini.value(QStringLiteral("forceTcpMedia"), false).toBool();
    ini.endGroup();

    ini.beginGroup(QStringLiteral("pushToTalk"));
    settings.pushToTalk.enabled = ini.value(QStringLiteral("enabled"), false).toBool();
    const QString shortcut = ini.value(QStringLiteral("shortcut")).toString().trimmed();
    if (!shortcut.isEmpty()) settings.pushToTalk.shortcut = shortcut;
    ini.endGroup();

    ini.beginGroup(QStringLiteral("stage"));
    const QString stageMode = ini.value(QStringLiteral("mode")).toString();
    if (stageMode == QLatin1String("fit") || stageMode == QLatin1String("fill") ||
        stageMode == QLatin1String("actual")) {
        settings.stage.mode = stageMode;
    }
    ini.endGroup();

    ini.beginGroup(QStringLiteral("tray"));
    settings.tray.closeToTray = ini.value(QStringLiteral("closeToTray"), true).toBool();
    ini.endGroup();

    ini.beginGroup(QStringLiteral("update"));
    settings.updates.checkOnStartup = ini.value(QStringLiteral("checkOnStartup"), true).toBool();
    const qint64 lastCheck = ini.value(QStringLiteral("lastCheckUtc"), 0).toLongLong();
    if (lastCheck > 0) settings.updates.lastCheckUtc = lastCheck;
    ini.endGroup();

    ini.beginGroup(QStringLiteral("appearance"));
    const QString theme = ini.value(QStringLiteral("theme"), QStringLiteral("dark")).toString();
    if (theme == QLatin1String("dark") || theme == QLatin1String("oled") ||
        theme == QLatin1String("aubergine") || theme == QLatin1String("light")) {
        settings.appearance.theme = theme;
    }
    const QString accent = ini.value(QStringLiteral("accentColor"), QStringLiteral("#5865f2")).toString();
    const QColor parsedAccent(accent);
    if (parsedAccent.isValid()) settings.appearance.accentColor = parsedAccent.name();
    settings.appearance.scalePercent =
        ClampInt(ini.value(QStringLiteral("scalePercent"), 100).toInt(), 90, 120, 100);
    ini.endGroup();

    // Per-user audio is a JSON map under one key: nicknames are free text (and
    // may contain '/'), so they must not become INI group names. The JSON is
    // base64-encoded because INI treats quotes and backslashes specially.
    const QByteArray encoded =
        QByteArray::fromBase64(ini.value(QStringLiteral("userAudio/profiles")).toByteArray());
    const QJsonDocument profiles = QJsonDocument::fromJson(encoded);
    const QJsonObject profileObject = profiles.object();
    for (auto it = profileObject.constBegin(); it != profileObject.constEnd(); ++it) {
        const QString name = it.key();
        if (name.isEmpty()) continue;
        const QJsonObject entry = it.value().toObject();
        UserAudioSettings audio;
        audio.voiceVolume = ClampVolume(entry.value(QStringLiteral("voiceVolume")));
        audio.screenVolume = ClampVolume(entry.value(QStringLiteral("screenVolume")));
        audio.muted = entry.value(QStringLiteral("muted")).toBool(false);
        settings.userAudio.insert(name, audio);
    }

    settings.windowGeometry = ini.value(QStringLiteral("window/geometry")).toByteArray();
    return settings;
}

void AppSettings::Save() const { SaveTo(FilePath()); }

void AppSettings::SaveTo(const QString& path) const {
    if (path.isEmpty()) return;
    const QDir directory = QFileInfo(path).absoluteDir();
    if (!directory.exists()) directory.mkpath(QStringLiteral("."));

    QSettings ini(path, QSettings::IniFormat);

    // The INI file belongs entirely to AppSettings, so rewriting it from scratch
    // keeps it deterministic: no stale per-user groups after a nickname is
    // forgotten, and no leftovers from older versions.
    ini.clear();

    ini.beginGroup(QStringLiteral("audio"));
    ini.setValue(QStringLiteral("captureDeviceId"), audio.captureDeviceId);
    ini.setValue(QStringLiteral("captureDeviceName"), audio.captureDeviceName);
    ini.setValue(QStringLiteral("playbackDeviceId"), audio.playbackDeviceId);
    ini.setValue(QStringLiteral("playbackDeviceName"), audio.playbackDeviceName);
    ini.setValue(QStringLiteral("microphoneGain"), static_cast<double>(audio.microphoneGain));
    ini.setValue(QStringLiteral("masterVolume"), audio.masterVolume);
    ini.setValue(QStringLiteral("shareSystemAudio"), audio.shareSystemAudio);
    ini.setValue(QStringLiteral("echoCancellation"), audio.echoCancellation);
    ini.setValue(QStringLiteral("noiseSuppression"), audio.noiseSuppression);
    ini.setValue(QStringLiteral("automaticGain"), audio.automaticGain);
    ini.setValue(QStringLiteral("voiceActivity"), audio.voiceActivity);
    ini.setValue(QStringLiteral("voiceActivityThresholdDb"), audio.voiceActivityThresholdDb);
    ini.setValue(QStringLiteral("noiseSuppressionLevel"), audio.noiseSuppressionLevel);
    ini.endGroup();

    ini.beginGroup(QStringLiteral("identity"));
    ini.setValue(QStringLiteral("nickname"), identity.nickname);
    ini.setValue(QStringLiteral("host"), identity.host);
    ini.setValue(QStringLiteral("port"), identity.port);
    ini.endGroup();

    ini.beginGroup(QStringLiteral("video"));
    ini.setValue(QStringLiteral("fps"), video.fps);
    ini.setValue(QStringLiteral("jpegQuality"), video.jpegQuality);
    ini.setValue(QStringLiteral("maxWidth"), video.maxWidth);
    ini.setValue(QStringLiteral("bitrateMbps"), video.bitrateMbps);
    ini.setValue(QStringLiteral("preferH264"), video.preferH264);
    ini.setValue(QStringLiteral("captureCursor"), video.captureCursor);
    ini.setValue(QStringLiteral("captureGpu"), video.captureGpu);
    ini.endGroup();

    ini.beginGroup(QStringLiteral("network"));
    ini.setValue(QStringLiteral("forceTcpMedia"), network.forceTcpMedia);
    ini.endGroup();

    ini.beginGroup(QStringLiteral("pushToTalk"));
    ini.setValue(QStringLiteral("enabled"), pushToTalk.enabled);
    ini.setValue(QStringLiteral("shortcut"), pushToTalk.shortcut);
    ini.endGroup();

    ini.beginGroup(QStringLiteral("stage"));
    ini.setValue(QStringLiteral("mode"), stage.mode);
    ini.endGroup();

    ini.beginGroup(QStringLiteral("tray"));
    ini.setValue(QStringLiteral("closeToTray"), tray.closeToTray);
    ini.endGroup();

    ini.beginGroup(QStringLiteral("update"));
    ini.setValue(QStringLiteral("checkOnStartup"), updates.checkOnStartup);
    ini.setValue(QStringLiteral("lastCheckUtc"), updates.lastCheckUtc);
    ini.endGroup();

    ini.beginGroup(QStringLiteral("appearance"));
    ini.setValue(QStringLiteral("theme"), appearance.theme);
    ini.setValue(QStringLiteral("accentColor"), appearance.accentColor);
    ini.setValue(QStringLiteral("scalePercent"), appearance.scalePercent);
    ini.endGroup();

    QJsonObject profiles;
    for (auto it = userAudio.constBegin(); it != userAudio.constEnd(); ++it) {
        QJsonObject entry;
        entry.insert(QStringLiteral("voiceVolume"), it.value().voiceVolume);
        entry.insert(QStringLiteral("screenVolume"), it.value().screenVolume);
        entry.insert(QStringLiteral("muted"), it.value().muted);
        profiles.insert(it.key(), entry);
    }
    ini.setValue(QStringLiteral("userAudio/profiles"),
                 QString::fromLatin1(QJsonDocument(profiles).toJson(QJsonDocument::Compact).toBase64()));

    ini.setValue(QStringLiteral("window/geometry"), windowGeometry);
    ini.sync();
}

} // namespace vibez::ui
