#pragma once

#include <QDialog>
#include <QRect>

class QKeyEvent;
class QMouseEvent;
class QPaintEvent;

namespace vibez::ui {

// Translucent overlay spanning the whole virtual desktop so the user can drag
// a rectangle around the part of the screen worth sharing. The selection keeps
// the live desktop visible through the cut-out, which is less confusing than a
// frozen screenshot on multi-monitor setups.
class RegionSelector : public QDialog {
    Q_OBJECT

public:
    explicit RegionSelector(QWidget* parent = nullptr);

    // Selection in global (logical) screen coordinates.
    [[nodiscard]] QRect selectedRegion() const;

    // Maps a global logical rectangle to a capture::Source region: the monitor
    // that contains it plus the rectangle in that monitor's physical pixels
    // (the coordinate space Windows Graphics Capture crops in). Returns false
    // when the rectangle does not intersect any monitor.
    static bool ToRegionSource(const QRect& globalLogical, int& monitorIndex, QRect& region);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    QPoint origin_;
    QPoint current_;
    bool dragging_{};
    QRect selection_;
};

} // namespace vibez::ui
