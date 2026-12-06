#pragma once

#include "client/capture/ScreenCapture.hpp"
#include "client/ui/SettingsStore.hpp"

#include <QDialog>
#include <QStringList>
#include <QVector>

#include <memory>

class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;
class QTimer;

namespace vibez::ui {

// Pre-flight dialog shown before a screen share starts. It offers quality
// presets, a live preview of the picked source, an optional region cut-out and
// the codec/cursor/system-audio switches, then hands the choices back to
// MainWindow which owns the real capture and encoder.
class ShareDialog : public QDialog {
    Q_OBJECT

public:
    ShareDialog(const AppSettings& settings, const vibez::capture::Source& lastSource,
                bool h264Available, bool serverSupportsH264, QWidget* parent = nullptr);
    ~ShareDialog() override;

    [[nodiscard]] vibez::capture::Source source() const;
    [[nodiscard]] int fps() const;
    [[nodiscard]] int jpegQuality() const;
    [[nodiscard]] int maxWidth() const;
    [[nodiscard]] int bitrateMbps() const;
    [[nodiscard]] bool preferH264() const;
    [[nodiscard]] bool captureCursor() const;
    [[nodiscard]] bool shareSystemAudio() const;
    [[nodiscard]] bool hasSource() const { return !sources_.isEmpty(); }

    // Stops the preview capture before the caller starts the real one.
    void releasePreview();

private:
    void buildUi(const AppSettings& settings);
    void populateSources(const vibez::capture::Source& lastSource);
    void rebuildSourceCombo(int select);
    [[nodiscard]] vibez::capture::Source currentSource() const;
    void sourceChanged();
    void applyPreset(int index);
    void refreshSummary();
    void chooseRegion();
    void restartPreview();
    void tickPreview();

    QComboBox* presets_{};
    QComboBox* sourceBox_{};
    QComboBox* fps_{};
    QComboBox* quality_{};
    QComboBox* resolution_{};
    QComboBox* bitrate_{};
    QComboBox* codec_{};
    QCheckBox* cursor_{};
    QCheckBox* systemAudio_{};
    QLabel* preview_{};
    QLabel* summary_{};
    QLabel* codecHint_{};
    QPushButton* regionButton_{};
    QTimer* previewTimer_{};

    std::unique_ptr<vibez::capture::ScreenCapture> previewCapture_;
    QVector<vibez::capture::Source> sources_;
    QStringList labels_;
    bool h264Available_{};
    bool serverSupportsH264_{};
    bool populating_{};
};

} // namespace vibez::ui
