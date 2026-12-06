#pragma once

#include "client/ui/ScreenStage.hpp"

#include <QImage>
#include <QString>
#include <QVector>
#include <QWidget>

class QComboBox;
class QLabel;
class QPushButton;
class QSlider;

namespace vibez::ui {

// Discord-style pop-out viewer for one participant's screen. It owns its own
// ScreenStage, a title bar with the sharer picker and presentation controls, and
// a footer with the shared-computer-sound volume. MainWindow keeps it in sync
// with presence and pushes only the chosen stream into it.
class ScreenViewer : public QWidget {
    Q_OBJECT

public:
    struct Sharer {
        quint32 id{};
        QString name;
    };

    explicit ScreenViewer(QWidget* parent = nullptr);

    // Rebuilds the sharer picker. `activeId` keeps the current selection when
    // the presence update still contains it.
    void setSharers(const QVector<Sharer>& sharers, quint32 activeId);
    void setActive(quint32 id, const QString& name);
    void setFrame(const QImage& image);
    void clearFrame(const QString& message);
    void setMode(ScreenStage::Mode mode);
    void setScreenVolume(int percent);
    void setFullScreenActive(bool active);
    void setPipActive(bool active);
    void setRecordingActive(bool active);
    void refreshControls();
    void present();

    [[nodiscard]] ScreenStage* stage() const;
    [[nodiscard]] quint32 activeId() const;
    [[nodiscard]] ScreenStage::Mode mode() const;
    [[nodiscard]] bool hasFrame() const;

signals:
    void dismissed();
    void sharerSelected(quint32 id);
    void screenVolumeChanged(quint32 id, int percent);
    // Emitted when the user lets go of the volume slider, so the caller can
    // persist the value only once instead of on every pixel of the drag.
    void volumeCommitted();
    void keyframeRequested(quint32 id);
    void modeChanged(ScreenStage::Mode mode);
    void fullScreenRequested();
    void pipRequested();
    void recordToggled(bool active);

protected:
    void keyPressEvent(QKeyEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

private:
    void syncSharerSelection();

    ScreenStage* stage_{};
    QComboBox* sharerBox_{};
    QLabel* title_{};
    QLabel* liveBadge_{};
    QLabel* volumeLabel_{};
    QSlider* volume_{};
    QPushButton* fitButton_{};
    QPushButton* fillButton_{};
    QPushButton* actualButton_{};
    QPushButton* keyframeButton_{};
    QPushButton* recordButton_{};
    QPushButton* pipButton_{};
    QPushButton* fullScreenButton_{};
    QPushButton* closeButton_{};
    QVector<Sharer> sharers_;
    quint32 activeId_{};
    bool fullScreenActive_{};
    bool pipActive_{};
    bool syncing_{};
};

} // namespace vibez::ui
