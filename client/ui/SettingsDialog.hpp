#pragma once

#include "client/ui/SettingsStore.hpp"

#include <QDialog>
#include <QElapsedTimer>
#include <QTimer>

#include <memory>

class QCheckBox;
class QComboBox;
class QKeySequenceEdit;
class QLabel;
class QLineEdit;
class QListWidget;
class QProgressBar;
class QPushButton;
class QSlider;
class QSpinBox;
class QStackedWidget;

namespace vibez::ui {

class MicProbe;
class TonePlayer;

// Audio devices, identity and video preferences. The dialog only edits values:
// the caller decides what to do with them (reconnect, apply audio, persist).
class SettingsDialog : public QDialog {
    Q_OBJECT

public:
    SettingsDialog(const AppSettings& settings, bool connected, QWidget* parent = nullptr);
    ~SettingsDialog() override;

    [[nodiscard]] AppSettings settings() const;

signals:
    // The user asked to reconnect so a new nickname takes effect.
    void reconnectRequested();

protected:
    void accept() override;
    void reject() override;

private:
    void buildAudioTab(QWidget* tab);
    void buildIdentityTab(QWidget* tab);
    void buildVideoTab(QWidget* tab);
    void reloadDevices();
    void saveWidgets();
    void stopTests();
    void updateTestLevels();
    void toggleMicrophoneTest(bool active);
    void startSpeakerTest();
    void updateGainLabel(int value);
    void updateMasterLabel(int value);

    AppSettings settings_;
    bool connected_{};

    QListWidget* sections_{};
    QStackedWidget* stack_{};

    QComboBox* micCombo_{};
    QComboBox* speakerCombo_{};
    QPushButton* refreshButton_{};
    QPushButton* testMicButton_{};
    QPushButton* testSpeakerButton_{};
    QProgressBar* testLevel_{};
    QLabel* testStatus_{};
    QSlider* gainSlider_{};
    QLabel* gainLabel_{};
    QSlider* masterSlider_{};
    QLabel* masterLabel_{};
    QCheckBox* shareSystemAudio_{};

    QLineEdit* nicknameEdit_{};
    QLineEdit* hostEdit_{};
    QSpinBox* portSpin_{};
    QPushButton* reconnectButton_{};

    QSpinBox* fpsSpin_{};
    QSpinBox* qualitySpin_{};
    QSpinBox* widthSpin_{};
    QComboBox* bitrateCombo_{};
    QCheckBox* pushToTalkCheck_{};
    QKeySequenceEdit* pushToTalkKey_{};

    QTimer testTimer_;
    QElapsedTimer testElapsed_;
    std::unique_ptr<MicProbe> micProbe_;
    std::unique_ptr<TonePlayer> tone_;
    bool micTesting_{};
    bool tonePlaying_{};
};

} // namespace vibez::ui
