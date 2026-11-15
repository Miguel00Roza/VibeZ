#include "client/ui/ScreenStage.hpp"

#include "tests/TestSupport.hpp"

#include <QApplication>
#include <QColor>
#include <QImage>
#include <QMouseEvent>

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
    TestDoubleClickOnlyFiresWithFrame();
    return vibez::test::Finish("vibez_screen_stage_tests");
}
