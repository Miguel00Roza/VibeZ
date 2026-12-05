#include "client/ui/ScreenStage.hpp"

#include "tests/TestSupport.hpp"

#include <QApplication>
#include <QColor>
#include <QImage>
#include <QMouseEvent>

#include <cmath>

namespace {

using vibez::ui::ScreenStage;
using vibez::ui::StageWindow;

QImage SolidFrame(const QColor& color, const QSize& size = QSize(640, 360)) {
    QImage image(size, QImage::Format_RGB32);
    image.fill(color);
    return image;
}

void TestPlaceholderAndFrameLifecycle() {
    ScreenStage stage;
    CHECK(!stage.hasFrame());
    CHECK(stage.frame().isNull());

    const QString placeholder = QStringLiteral("Aguardando transmissão");
    stage.clearFrame(placeholder);

    const QImage frame = SolidFrame(QColor(220, 40, 40));
    stage.setFrame(frame);
    CHECK(stage.hasFrame());
    CHECK(stage.frame().size() == frame.size());

    // A null image must not erase what is already on screen.
    stage.setFrame({});
    CHECK(stage.hasFrame());

    stage.clearFrame(placeholder);
    CHECK(!stage.hasFrame());
    CHECK(stage.frame().isNull());
}

void TestModeAndZoomClamping() {
    ScreenStage stage;
    CHECK(stage.mode() == ScreenStage::Mode::Fit);

    stage.setMode(ScreenStage::Mode::Fill);
    CHECK(stage.mode() == ScreenStage::Mode::Fill);
    stage.setMode(ScreenStage::Mode::Actual);
    CHECK(stage.mode() == ScreenStage::Mode::Actual);

    CHECK(stage.zoom() == 1.0);
    stage.setZoom(10.0);
    CHECK(stage.zoom() == 4.0);
    stage.setZoom(0.01);
    CHECK(stage.zoom() == 0.5);
    stage.resetZoom();
    CHECK(stage.zoom() == 1.0);
}

// Paints each mode into an offscreen image: the picture must reach the centre
// and stay centred, which is the whole contract of the new stage widget.
void TestPaintCentersFrameInEveryMode() {
    for (const ScreenStage::Mode mode :
         {ScreenStage::Mode::Fit, ScreenStage::Mode::Fill, ScreenStage::Mode::Actual}) {
        ScreenStage stage;
        stage.setMode(mode);
        stage.setFrame(SolidFrame(QColor(30, 160, 90)));
        stage.resize(320, 180);

        QImage canvas(stage.size(), QImage::Format_ARGB32);
        canvas.fill(Qt::black);
        stage.render(&canvas);

        const QColor center = canvas.pixelColor(canvas.width() / 2, canvas.height() / 2);
        CHECK_MSG(center.green() > 120 && center.red() < 100,
                  center.name().toStdString() + " in mode " + std::to_string(static_cast<int>(mode)));
    }
}

// Individual windows must not be openable without a frame, and closing them has
// to tell the main window so its toggle buttons reset.
void TestStageWindowsLifecycle() {
    for (const StageWindow::Role role : {StageWindow::Role::FullScreen, StageWindow::Role::Pip}) {
        StageWindow window(role);
        CHECK(window.stage() != nullptr);
        CHECK(window.stage()->hasFrame() == false);

        window.stage()->setFrame(SolidFrame(QColor(10, 20, 200)));
        CHECK(window.stage()->hasFrame());

        bool dismissed = false;
        QObject::connect(&window, &StageWindow::dismissed, [&dismissed] { dismissed = true; });
        window.close();
        CHECK(dismissed);
    }
}

// A zoomed or 1:1 picture larger than the widget can be dragged to inspect the
// edges; when the whole picture fits, the same drag must do nothing.
void TestDragPansOnlyWhenThePictureOverflows() {
    const auto drag = [](ScreenStage& stage, const QPointF& from, const QPointF& to) {
        QMouseEvent press(QEvent::MouseButtonPress, from, from, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(&stage, &press);
        QMouseEvent move(QEvent::MouseMove, to, to, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(&stage, &move);
        QMouseEvent release(QEvent::MouseButtonRelease, to, to, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(&stage, &release);
    };

    ScreenStage stage;
    stage.resize(200, 100);
    stage.setFrame(SolidFrame(QColor(10, 20, 200), QSize(640, 360)));

    // Fit at 1:1 keeps the picture inside the widget: dragging is inert.
    drag(stage, QPointF(40, 40), QPointF(90, 60));
    CHECK(std::abs(stage.panOffset().x()) < 0.01 && std::abs(stage.panOffset().y()) < 0.01);

    stage.setMode(ScreenStage::Mode::Actual);
    drag(stage, QPointF(40, 40), QPointF(70, 60));
    CHECK(std::abs(stage.panOffset().x() - 30.0) < 0.01);
    CHECK(std::abs(stage.panOffset().y() - 20.0) < 0.01);

    // Switching presentation resets the offset so the new framing starts centred.
    stage.setMode(ScreenStage::Mode::Fit);
    CHECK(std::abs(stage.panOffset().x()) < 0.01 && std::abs(stage.panOffset().y()) < 0.01);

    // Picture-in-picture opts out: the gesture belongs to the floating window.
    stage.setMode(ScreenStage::Mode::Actual);
    stage.setPanningEnabled(false);
    drag(stage, QPointF(40, 40), QPointF(90, 60));
    CHECK(std::abs(stage.panOffset().x()) < 0.01 && std::abs(stage.panOffset().y()) < 0.01);
}

void TestDoubleClickOnlyFiresWithFrame() {
    ScreenStage stage;
    stage.resize(200, 100);

    int doubleClicks = 0;
    QObject::connect(&stage, &ScreenStage::doubleClicked, [&doubleClicks] { ++doubleClicks; });

    const auto doubleClick = [&stage] {
        QMouseEvent press(QEvent::MouseButtonDblClick, QPointF(10, 10), QPointF(10, 10), Qt::LeftButton,
                          Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(&stage, &press);
    };

    doubleClick();
    CHECK(doubleClicks == 0);

    stage.setFrame(SolidFrame(QColor(255, 255, 255), QSize(64, 64)));
    doubleClick();
    CHECK(doubleClicks == 1);
}

} // namespace

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    TestPlaceholderAndFrameLifecycle();
    TestModeAndZoomClamping();
    TestPaintCentersFrameInEveryMode();
    TestStageWindowsLifecycle();
    TestDragPansOnlyWhenThePictureOverflows();
    TestDoubleClickOnlyFiresWithFrame();
    return vibez::test::Finish("vibez_screen_stage_tests");
}
