#include "client/ui/SettingsDialog.hpp"
#include "client/ui/SettingsStore.hpp"
#include "tests/TestSupport.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <QStackedWidget>

#include <cmath>
#include <string>

namespace {

using vibez::ui::AppSettings;
using vibez::ui::SettingsDialog;

// The dialog is built in code, so the widgets are reached by object name. A
// renamed widget is a test failure, not a silent skip.
template <typename T>
T* Find(QWidget& dialog, const char* name) {
    T* widget = dialog.findChild<T*>(QString::fromLatin1(name));
    CHECK_MSG(widget != nullptr, std::string("widget ausente: ") + name);
    return widget;
}

std::string ToUtf8(const QString& text) { return text.toStdString(); }

void TestWidgetsReflectTheSavedSettings() {
    AppSettings saved;
    saved.audio.microphoneGain = 1.35F;
    saved.audio.masterVolume = 72;
    saved.audio.shareSystemAudio = false;
    saved.audio.echoCancellation = false;
    saved.audio.noiseSuppression = false;
    saved.audio.automaticGain = false;
    saved.audio.voiceActivity = false;
    saved.audio.voiceActivityThresholdDb = -33;
    saved.audio.noiseSuppressionLevel = -40;
    saved.identity.nickname = QStringLiteral("Miguel");
    saved.identity.host = QStringLiteral("192.168.0.10");
    saved.identity.port = 29000;
    saved.video.fps = 20;
    saved.video.jpegQuality = 75;
    saved.video.maxWidth = 1280;
    saved.video.bitrateMbps = 12;
    saved.video.captureGpu = false;
    saved.pushToTalk.enabled = true;
    saved.pushToTalk.shortcut = QStringLiteral("Ctrl+Alt+V");
    saved.updates.checkOnStartup = false;

    SettingsDialog dialog(saved, true);

    auto* sections = dialog.findChild<QListWidget*>(QStringLiteral("settingsSections"));
    CHECK(sections != nullptr);
    if (sections) {
        CHECK(sections->count() == 5);
        CHECK(sections->item(0)->text() == QStringLiteral("Aparência"));
        CHECK(sections->item(1)->text() == QStringLiteral("Áudio"));
        CHECK(sections->item(2)->text() == QStringLiteral("Identidade"));
        CHECK(sections->item(3)->text() == QStringLiteral("Vídeo"));
        CHECK(sections->item(4)->text() == QStringLiteral("Atualizações"));
    }
    auto* stack = dialog.findChild<QStackedWidget*>(QStringLiteral("settingsStack"));
    CHECK(stack != nullptr);
    if (stack) CHECK(stack->count() == 5);

    auto* gain = Find<QSlider>(dialog, "gainSlider");
    auto* master = Find<QSlider>(dialog, "masterSlider");
    auto* nickname = Find<QLineEdit>(dialog, "nicknameEdit");
    auto* port = Find<QSpinBox>(dialog, "portSpin");
    auto* fps = Find<QSpinBox>(dialog, "fpsSpin");
    auto* bitrate = Find<QComboBox>(dialog, "bitrateCombo");
    auto* captureGpu = Find<QCheckBox>(dialog, "captureGpuCheck");
    auto* shareAudio = Find<QCheckBox>(dialog, "shareSystemAudio");
    auto* echo = Find<QCheckBox>(dialog, "echoCancellation");
    auto* noise = Find<QCheckBox>(dialog, "noiseSuppression");
    auto* agc = Find<QCheckBox>(dialog, "automaticGain");
    auto* vad = Find<QCheckBox>(dialog, "voiceActivity");
    auto* noiseLevel = Find<QSlider>(dialog, "noiseLevelSlider");
    auto* vadThreshold = Find<QSlider>(dialog, "vadThresholdSlider");
    auto* pushToTalk = Find<QCheckBox>(dialog, "pushToTalkCheck");
    auto* pushToTalkKey = Find<QKeySequenceEdit>(dialog, "pushToTalkKey");
    auto* reconnect = Find<QPushButton>(dialog, "reconnectButton");
    auto* updateOnStartup = Find<QCheckBox>(dialog, "checkUpdatesOnStartup");
    if (!gain || !master || !nickname || !port || !fps || !bitrate || !captureGpu || !shareAudio || !echo || !noise ||
        !agc || !vad || !noiseLevel || !vadThreshold || !pushToTalk || !pushToTalkKey || !reconnect || !updateOnStartup) {
        return;
    }

    CHECK(gain->value() == 135);
    CHECK(master->value() == 72);
    CHECK(nickname->text() == QStringLiteral("Miguel"));
    CHECK(port->value() == 29000);
    CHECK(fps->value() == 20);
    CHECK(bitrate->currentData().toInt() == 12);
    CHECK(!captureGpu->isChecked());
    CHECK(!shareAudio->isChecked());
    CHECK(!echo->isChecked());
    CHECK(!noise->isChecked());
    CHECK(!agc->isChecked());
    CHECK(!vad->isChecked());
    CHECK(noiseLevel->value() == -40);
    CHECK(vadThreshold->value() == -33);
    CHECK(!vadThreshold->isEnabled()); // gate is off, so its threshold is inert
    CHECK(pushToTalk->isChecked());
    // The shortcut editor only makes sense while push-to-talk is on.
    CHECK(pushToTalkKey->isEnabled());
    CHECK(reconnect->isEnabled()); // online: the reconnect shortcut is available
    CHECK(!updateOnStartup->isChecked());
}

void TestReconnectIsOnlyOfferedWhenConnected() {
    SettingsDialog offline(AppSettings{}, false);
    auto* reconnect = Find<QPushButton>(offline, "reconnectButton");
    if (reconnect) CHECK(!reconnect->isEnabled());
}

void TestAcceptCopiesTheWidgetsBack() {
    AppSettings original;
    original.identity.nickname = QStringLiteral("Antigo");
    SettingsDialog dialog(original, false);

    auto* gain = Find<QSlider>(dialog, "gainSlider");
    auto* master = Find<QSlider>(dialog, "masterSlider");
    auto* nickname = Find<QLineEdit>(dialog, "nicknameEdit");
    auto* host = Find<QLineEdit>(dialog, "hostEdit");
    auto* port = Find<QSpinBox>(dialog, "portSpin");
    auto* fps = Find<QSpinBox>(dialog, "fpsSpin");
    auto* quality = Find<QSpinBox>(dialog, "qualitySpin");
    auto* width = Find<QSpinBox>(dialog, "widthSpin");
    auto* bitrate = Find<QComboBox>(dialog, "bitrateCombo");
    auto* captureGpu = Find<QCheckBox>(dialog, "captureGpuCheck");
    auto* preferH264 = Find<QCheckBox>(dialog, "preferH264Check");
    auto* captureCursor = Find<QCheckBox>(dialog, "captureCursorCheck");
    auto* shareAudio = Find<QCheckBox>(dialog, "shareSystemAudio");
    auto* echo = Find<QCheckBox>(dialog, "echoCancellation");
    auto* noise = Find<QCheckBox>(dialog, "noiseSuppression");
    auto* agc = Find<QCheckBox>(dialog, "automaticGain");
    auto* vad = Find<QCheckBox>(dialog, "voiceActivity");
    auto* noiseLevel = Find<QSlider>(dialog, "noiseLevelSlider");
    auto* vadThreshold = Find<QSlider>(dialog, "vadThresholdSlider");
    auto* pushToTalk = Find<QCheckBox>(dialog, "pushToTalkCheck");
    auto* updateOnStartup = Find<QCheckBox>(dialog, "checkUpdatesOnStartup");
    if (!gain || !master || !nickname || !host || !port || !fps || !quality || !width || !bitrate ||
        !captureGpu || !preferH264 || !captureCursor || !shareAudio || !echo || !noise || !agc || !vad ||
        !noiseLevel || !vadThreshold || !pushToTalk || !updateOnStartup) {
        return;
    }

    gain->setValue(150);
    master->setValue(60);
    nickname->setText(QStringLiteral("Novo"));
    host->setText(QStringLiteral("10.0.0.5"));
    port->setValue(32000);
    fps->setValue(15);
    quality->setValue(70);
    width->setValue(1920);
    bitrate->setCurrentIndex(bitrate->findData(20));
    captureGpu->setChecked(false);
    preferH264->setChecked(false);
    captureCursor->setChecked(false);
    shareAudio->setChecked(false);
    echo->setChecked(false);
    noise->setChecked(false);
    agc->setChecked(false);
    vad->setChecked(false);
    noiseLevel->setValue(-35);
    vadThreshold->setValue(-20);
    pushToTalk->setChecked(true);
    updateOnStartup->setChecked(true);

    // QDialog::accept is public; the override is virtual, so the dialog still
    // runs its own saveWidgets() before closing.
    static_cast<QDialog&>(dialog).accept();

    const AppSettings saved = dialog.settings();
    CHECK_MSG(std::fabs(saved.audio.microphoneGain - 1.50F) < 0.001F, ToUtf8(QString::number(saved.audio.microphoneGain)));
    CHECK(saved.audio.masterVolume == 60);
    CHECK(saved.identity.nickname == QStringLiteral("Novo"));
    CHECK(saved.identity.host == QStringLiteral("10.0.0.5"));
    CHECK(saved.identity.port == 32000);
    CHECK(saved.video.fps == 15);
    CHECK(saved.video.jpegQuality == 70);
    CHECK(saved.video.maxWidth == 1920);
    CHECK(saved.video.bitrateMbps == 20);
    CHECK(!saved.video.captureGpu);
    CHECK(!saved.video.preferH264);
    CHECK(!saved.video.captureCursor);
    CHECK(!saved.audio.shareSystemAudio);
    CHECK(!saved.audio.echoCancellation);
    CHECK(!saved.audio.noiseSuppression);
    CHECK(!saved.audio.automaticGain);
    CHECK(!saved.audio.voiceActivity);
    CHECK(saved.audio.noiseSuppressionLevel == -35);
    CHECK(saved.audio.voiceActivityThresholdDb == -20);
    CHECK(saved.pushToTalk.enabled);
    CHECK(saved.pushToTalk.shortcut == QStringLiteral("Ctrl+Space"));
    CHECK(saved.updates.checkOnStartup);
}

void TestCancelDoesNotTouchTheSettings() {
    AppSettings original;
    original.audio.masterVolume = 80;
    SettingsDialog dialog(original, false);

    auto* master = Find<QSlider>(dialog, "masterSlider");
    if (master) master->setValue(10);
    static_cast<QDialog&>(dialog).reject();

    CHECK(dialog.settings().audio.masterVolume == 80);
}

void TestMissingMicrophoneReportsAnErrorAndSwitchesOff() {
    AppSettings saved;
    saved.audio.captureDeviceId = QStringLiteral("{0.0.1.00000000}.{microfone-que-nao-existe}");
    saved.audio.captureDeviceName = QStringLiteral("Microfone removido");
    SettingsDialog dialog(saved, false);

    auto* combo = Find<QComboBox>(dialog, "micCombo");
    auto* button = Find<QPushButton>(dialog, "testMicButton");
    auto* status = Find<QLabel>(dialog, "testStatus");
    if (!combo || !button || !status) return;

    // A device that is no longer plugged in stays selected (with a warning)
    // instead of silently switching to the default microphone.
    CHECK_MSG(combo->currentData().toString() == saved.audio.captureDeviceId,
              ToUtf8(combo->currentData().toString()));
    CHECK_MSG(combo->currentText().contains(QString::fromUtf8("indisponível")), ToUtf8(combo->currentText()));

    button->setChecked(true);
    CHECK(!button->isChecked());
    CHECK_MSG(status->text().contains(QString::fromUtf8("Não foi possível abrir o microfone")),
              ToUtf8(status->text()));
}

void TestMissingSpeakerReportsAnError() {
    AppSettings saved;
    saved.audio.playbackDeviceId = QStringLiteral("{0.0.0.00000000}.{saida-que-nao-existe}");
    saved.audio.playbackDeviceName = QStringLiteral("Saída removida");
    SettingsDialog dialog(saved, false);

    auto* button = Find<QPushButton>(dialog, "testSpeakerButton");
    auto* status = Find<QLabel>(dialog, "testStatus");
    if (!button || !status) return;

    button->click();
    CHECK_MSG(status->text().contains(QString::fromUtf8("Não foi possível abrir a saída")),
              ToUtf8(status->text()));
}

void TestPushToTalkEditorFollowsTheCheckBox() {
    SettingsDialog dialog(AppSettings{}, false);
    auto* check = Find<QCheckBox>(dialog, "pushToTalkCheck");
    auto* key = Find<QKeySequenceEdit>(dialog, "pushToTalkKey");
    if (!check || !key) return;

    CHECK(!check->isChecked());
    CHECK(!key->isEnabled());
    check->setChecked(true);
    CHECK(key->isEnabled());
}

} // namespace

int main(int argc, char** argv) {
    // No window is needed: the dialog is only built, edited and read back.
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);

    TestWidgetsReflectTheSavedSettings();
    TestReconnectIsOnlyOfferedWhenConnected();
    TestAcceptCopiesTheWidgetsBack();
    TestCancelDoesNotTouchTheSettings();
    TestMissingMicrophoneReportsAnErrorAndSwitchesOff();
    TestMissingSpeakerReportsAnError();
    TestPushToTalkEditorFollowsTheCheckBox();
    return vibez::test::Finish("vibez_settings_dialog_tests");
}
