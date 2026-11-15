#include "client/ui/Icons.hpp"

#include "tests/TestSupport.hpp"

#include <QApplication>
#include <QColor>
#include <QImage>
#include <QPixmap>

namespace {

using vibez::ui::icons::Glyph;

// The tray icon is the only piece of P1 that runs without a window, so the test
// pins the contract: it is generated at runtime, keeps transparency around the
// badge and renders differently when the microphone is muted.
void TestAppIconRendersBadge() {
    const QPixmap icon = vibez::ui::icons::appIcon(64);
    CHECK(!icon.isNull());
    CHECK(icon.deviceIndependentSize().toSize() == QSize(64, 64));

    const QImage image = icon.toImage();
    CHECK(image.hasAlphaChannel());
    // Corners stay transparent so the badge blends into any tray background.
    CHECK(qAlpha(image.pixel(0, 0)) == 0);
    // The middle is the white microphone over the accent plate: fully opaque and
    // never transparent.
    CHECK(qAlpha(image.pixel(image.width() / 2, image.height() / 2)) == 255);
}

void TestMutedIconDiffers() {
    const QImage normal = vibez::ui::icons::appIcon(64).toImage();
    const QImage muted = vibez::ui::icons::appIcon(64, true).toImage();
    CHECK(normal != muted);

    // The muted variant is greyscale except for the red slash, so a strongly red
    // opaque pixel proves the microphone-off state is visible at a glance.
    bool redFound = false;
    for (int y = 0; y < muted.height() && !redFound; ++y) {
        for (int x = 0; x < muted.width(); ++x) {
            const QColor pixel = muted.pixelColor(x, y);
            if (pixel.alpha() > 200 && pixel.red() > 180 && pixel.green() < 120 && pixel.blue() < 120) {
                redFound = true;
                break;
            }
        }
    }
    CHECK(redFound);
}

void TestGlyphsAndAvatarsKeepRequestedSize() {
    for (const Glyph glyph : {Glyph::Mic, Glyph::MicOff, Glyph::Monitor, Glyph::Gear, Glyph::Hangup}) {
        const QPixmap glyphPixmap = vibez::ui::icons::pixmap(glyph, QColor(QStringLiteral("#ffffff")), 18);
        CHECK(!glyphPixmap.isNull());
        CHECK(glyphPixmap.deviceIndependentSize().toSize() == QSize(18, 18));
    }

    const QPixmap avatar = vibez::ui::icons::avatar(QStringLiteral("Miguel"), 32);
    CHECK(!avatar.isNull());
    CHECK(avatar.deviceIndependentSize().toSize() == QSize(32, 32));
}

} // namespace

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    TestAppIconRendersBadge();
    TestMutedIconDiffers();
    TestGlyphsAndAvatarsKeepRequestedSize();
    return vibez::test::Finish("vibez_icons_tests");
}
