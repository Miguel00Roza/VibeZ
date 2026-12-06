#pragma once

#include <QImage>
#include <QPointF>
#include <QString>
#include <QWidget>

class QLabel;
class QPushButton;
class QTimer;

namespace vibez::ui {

// Displays one incoming screen frame. Unlike the old QLabel, it keeps the frame
// at native resolution and scales it while painting, so resizing the window or
// going full screen never degrades the picture, and fit/fill/1:1 plus zoom are
// just paint modes.
class ScreenStage : public QWidget {
    Q_OBJECT

public:
    enum class Mode { Fit, Fill, Actual };

    explicit ScreenStage(QWidget* parent = nullptr);

    void setFrame(const QImage& frame);
    void clearFrame(const QString& placeholder);
    void setPlaceholder(const QString& text);
    [[nodiscard]] bool hasFrame() const;
    [[nodiscard]] const QImage& frame() const;
    [[nodiscard]] Mode mode() const;
    void setMode(Mode mode);
    [[nodiscard]] qreal zoom() const;
    void setZoom(qreal zoom);
    void resetZoom();
    // Dragging pans a zoomed picture. Picture-in-picture disables it so the
    // same gesture moves the floating window instead.
    void setPanningEnabled(bool enabled);
    [[nodiscard]] bool panningEnabled() const;
    [[nodiscard]] QPointF panOffset() const;

signals:
    void doubleClicked();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;

private:
    [[nodiscard]] QRectF scaledRect() const;
    void clampPan();

    QImage image_;
    QString placeholder_;
    Mode mode_{Mode::Fit};
    qreal zoom_{1.0};
    QPointF pan_;
    QPoint lastMouse_;
    bool panning_{};
    bool panningEnabled_{true};
};

// Borderless window that mirrors the main stage either full screen or as a
// small always-on-top picture-in-picture. It owns its own ScreenStage so the
// paint mode (fit/fill/1:1, zoom) is independent from the embedded stage.
class StageWindow : public QWidget {
    Q_OBJECT

public:
    enum class Role { FullScreen, Pip };

    explicit StageWindow(Role role, QWidget* parent = nullptr);

    [[nodiscard]] ScreenStage* stage() const;
    void present();

signals:
    void dismissed();

protected:
    void keyPressEvent(QKeyEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void dismiss();
    void buildOverlay();
    void setStageMode(ScreenStage::Mode mode);
    void showOverlay();
    void hideOverlay();
    void positionOverlay();
    void updateZoomLabel();

    Role role_{};
    ScreenStage* stage_{};
    QLabel* hint_{};
    QWidget* overlay_{};
    QPushButton* fitButton_{};
    QPushButton* fillButton_{};
    QPushButton* actualButton_{};
    QTimer* overlayTimer_{};
    QLabel* zoomLabel_{};
    QPoint dragOffset_;
    bool dragging_{};
};

} // namespace vibez::ui
