#include "client/ui/SettingsStore.hpp"
#include "tests/TestSupport.hpp"

#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QTemporaryDir>

#include <string>

namespace {

using vibez::ui::AppSettings;

std::string ToUtf8(const QString& text) { return text.toStdString(); }

void TestDefaultsWhenTheFileIsMissing() {
    QTemporaryDir directory;
    CHECK(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("nao-existe.ini"));

    const AppSettings settings = AppSettings::LoadFrom(path);
    CHECK(settings.audio.captureDeviceId.isEmpty());
    CHECK(settings.audio.playbackDeviceId.isEmpty());
    CHECK(settings.audio.microphoneGain == 1.0F);
    CHECK(settings.audio.masterVolume == 100);
    CHECK(settings.audio.shareSystemAudio);
    CHECK(settings.audio.echoCancellation);
    CHECK(settings.audio.noiseSuppression);
    CHECK(settings.audio.automaticGain);
    CHECK(settings.audio.voiceActivity);
    CHECK(settings.audio.voiceActivityThresholdDb == -45);
    CHECK(settings.audio.noiseSuppressionLevel == -25);
    CHECK(settings.identity.nickname == QStringLiteral("Convidado"));
    CHECK(settings.identity.host == QStringLiteral("127.0.0.1"));
    CHECK(settings.identity.port == 28765);
    CHECK(settings.video.fps == 10);
    CHECK(settings.video.jpegQuality == 55);
    CHECK(settings.video.maxWidth == 960);
    CHECK(settings.video.bitrateMbps == 8);
    CHECK(settings.video.captureGpu);
    CHECK(settings.video.preferH264);
    CHECK(settings.video.captureCursor);
    CHECK(!settings.pushToTalk.enabled);
    CHECK(settings.pushToTalk.shortcut == QStringLiteral("Ctrl+Space"));
    CHECK(settings.stage.mode == QStringLiteral("fit"));
    CHECK(settings.tray.closeToTray);
    CHECK(settings.updates.checkOnStartup);
    CHECK(settings.updates.lastCheckUtc == 0);
    CHECK(settings.userAudio.isEmpty());
}

void TestRoundTrip() {
    QTemporaryDir directory;
    CHECK(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("sub/VibeZ.ini"));

    AppSettings written;
    written.audio.captureDeviceId = QStringLiteral("{0.0.1.00000000}.{mic}");
    written.audio.captureDeviceName = QStringLiteral("Headset Microphone");
    written.audio.playbackDeviceId = QStringLiteral("{0.0.0.00000000}.{out}");
    written.audio.playbackDeviceName = QStringLiteral("Fones de ouvido");
    written.audio.microphoneGain = 1.35F;
    written.audio.masterVolume = 72;
    written.audio.shareSystemAudio = false;
    written.audio.echoCancellation = false;
    written.audio.noiseSuppression = false;
    written.audio.automaticGain = false;
    written.audio.voiceActivity = false;
    written.audio.voiceActivityThresholdDb = -33;
    written.audio.noiseSuppressionLevel = -42;
    written.identity.nickname = QStringLiteral("Miguel");
    written.identity.host = QStringLiteral("192.168.0.10");
    written.identity.port = 29000;
    written.video.fps = 20;
    written.video.jpegQuality = 75;
    written.video.maxWidth = 1280;
    written.video.bitrateMbps = 12;
    written.video.captureGpu = false;
    written.video.preferH264 = false;
    written.video.captureCursor = false;
    written.pushToTalk.enabled = true;
    written.pushToTalk.shortcut = QStringLiteral("Ctrl+Alt+V");
    written.stage.mode = QStringLiteral("fill");
    written.tray.closeToTray = false;
    written.updates.checkOnStartup = false;
    written.updates.lastCheckUtc = 1767225600;
    vibez::ui::UserAudioSettings ana;
    ana.voiceVolume = 135;
    ana.screenVolume = 40;
    ana.muted = true;
    written.userAudio.insert(QStringLiteral("Ana"), ana);
    // A nickname with the INI group separators must round-trip too.
    vibez::ui::UserAudioSettings odd;
    odd.voiceVolume = 0;
    odd.screenVolume = 150;
    written.userAudio.insert(QStringLiteral("a/b\\c"), odd);
    written.windowGeometry = QByteArrayLiteral("geometry-blob");
    written.SaveTo(path);

    CHECK(QFile::exists(path));

    const AppSettings loaded = AppSettings::LoadFrom(path);
    CHECK(loaded.audio.captureDeviceId == written.audio.captureDeviceId);
    CHECK(loaded.audio.captureDeviceName == written.audio.captureDeviceName);
    CHECK(loaded.audio.playbackDeviceId == written.audio.playbackDeviceId);
    CHECK(loaded.audio.playbackDeviceName == written.audio.playbackDeviceName);
    CHECK_MSG(std::abs(loaded.audio.microphoneGain - 1.35F) < 0.001F,
              std::to_string(loaded.audio.microphoneGain));
    CHECK(loaded.audio.masterVolume == 72);
    CHECK(!loaded.audio.shareSystemAudio);
    CHECK(!loaded.audio.echoCancellation);
    CHECK(!loaded.audio.noiseSuppression);
    CHECK(!loaded.audio.automaticGain);
    CHECK(!loaded.audio.voiceActivity);
    CHECK(loaded.audio.voiceActivityThresholdDb == -33);
    CHECK(loaded.audio.noiseSuppressionLevel == -42);
    CHECK(loaded.identity.nickname == QStringLiteral("Miguel"));
    CHECK(loaded.identity.host == QStringLiteral("192.168.0.10"));
    CHECK(loaded.identity.port == 29000);
    CHECK(loaded.video.fps == 20);
    CHECK(loaded.video.jpegQuality == 75);
    CHECK(loaded.video.maxWidth == 1280);
    CHECK(loaded.video.bitrateMbps == 12);
    CHECK(!loaded.video.captureGpu);
    CHECK(!loaded.video.preferH264);
    CHECK(!loaded.video.captureCursor);
    CHECK(loaded.pushToTalk.enabled);
    CHECK(loaded.pushToTalk.shortcut == QStringLiteral("Ctrl+Alt+V"));
    CHECK(loaded.stage.mode == QStringLiteral("fill"));
    CHECK(!loaded.tray.closeToTray);
    CHECK(!loaded.updates.checkOnStartup);
    CHECK(loaded.updates.lastCheckUtc == 1767225600);
    CHECK(loaded.userAudio.size() == 2);
    const auto loadedAna = loaded.userAudio.constFind(QStringLiteral("Ana"));
    CHECK(loadedAna != loaded.userAudio.constEnd());
    if (loadedAna != loaded.userAudio.constEnd()) {
        CHECK(loadedAna->voiceVolume == 135);
        CHECK(loadedAna->screenVolume == 40);
        CHECK(loadedAna->muted);
    }
    const auto loadedOdd = loaded.userAudio.constFind(QStringLiteral("a/b\\c"));
    CHECK(loadedOdd != loaded.userAudio.constEnd());
    if (loadedOdd != loaded.userAudio.constEnd()) {
        CHECK(loadedOdd->voiceVolume == 0);
        CHECK(loadedOdd->screenVolume == 150);
        CHECK(!loadedOdd->muted);
    }
    CHECK(loaded.windowGeometry == QByteArrayLiteral("geometry-blob"));
}

void TestInvalidValuesFallBackToDefaults() {
    QTemporaryDir directory;
    CHECK(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("invalido.ini"));
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly | QIODevice::Text));
    file.write("[audio]\n"
               "microphoneGain=9.5\n"
               "masterVolume=500\n"
               "voiceActivityThresholdDb=-99\n"
               "noiseSuppressionLevel=-99\n"
               "[identity]\n"
               "nickname=abcdefghijklmnopqrstuvwxyz0123456789\n"
               "port=70000\n"
               "[video]\n"
               "fps=0\n"
               "jpegQuality=400\n"
               "maxWidth=10\n"
               "bitrateMbps=99\n");
    file.close();

    const AppSettings loaded = AppSettings::LoadFrom(path);
    CHECK(loaded.audio.microphoneGain == 2.0F); // clamped, not rejected
    CHECK(loaded.audio.masterVolume == 100);
    CHECK(loaded.audio.voiceActivityThresholdDb == -45); // out of range: fallback
    CHECK(loaded.audio.noiseSuppressionLevel == -25); // out of range: fallback
    // A nickname longer than the protocol limit is ignored, not truncated.
    CHECK(loaded.identity.nickname == QStringLiteral("Convidado"));
    CHECK(loaded.identity.port == 28765);
    CHECK(loaded.video.fps == 10);
    CHECK(loaded.video.jpegQuality == 55);
    CHECK(loaded.video.maxWidth == 960);
    CHECK(loaded.video.bitrateMbps == 8);
}

void TestStageModeValidationAndPruning() {
    QTemporaryDir directory;
    CHECK(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("palco.ini"));
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly | QIODevice::Text));
    // Out-of-range volumes inside the encoded profile map.
    const QByteArray blob =
        QJsonDocument(QJsonObject{{QStringLiteral("Fulano"),
                                   QJsonObject{{QStringLiteral("voiceVolume"), 999},
                                               {QStringLiteral("screenVolume"), -5}}}})
            .toJson(QJsonDocument::Compact)
            .toBase64();
    file.write("[stage]\n"
               "mode=zoom\n"
               "[userAudio]\n"
               "profiles=");
    file.write(blob);
    file.write("\n");
    file.close();

    AppSettings loaded = AppSettings::LoadFrom(path);
    // Unknown mode falls back to fit; out-of-range volumes fall back to 100.
    CHECK(loaded.stage.mode == QStringLiteral("fit"));
    CHECK(loaded.userAudio.value(QStringLiteral("Fulano")).voiceVolume == 100);
    CHECK(loaded.userAudio.value(QStringLiteral("Fulano")).screenVolume == 100);

    // Saving an empty map must remove the stale per-user groups.
    loaded.userAudio.clear();
    loaded.SaveTo(path);
    const AppSettings reloaded = AppSettings::LoadFrom(path);
    CHECK(reloaded.userAudio.isEmpty());
}

void TestEmptyPathIsSafe() {
    const AppSettings settings = AppSettings::LoadFrom(QString());
    CHECK(settings.identity.port == 28765);
    CHECK(settings.video.fps == 10);
    // Saving to an empty path must not throw or create anything.
    settings.SaveTo(QString());
    CHECK(true);
}

} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    TestDefaultsWhenTheFileIsMissing();
    TestRoundTrip();
    TestInvalidValuesFallBackToDefaults();
    TestStageModeValidationAndPruning();
    TestEmptyPathIsSafe();
    return vibez::test::Finish("vibez_settings_tests");
}
