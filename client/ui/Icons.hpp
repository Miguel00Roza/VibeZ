#pragma once

#include <QColor>
#include <QIcon>
#include <QPixmap>
#include <QString>

namespace vibez::ui::icons {

// Icons are drawn with QPainter instead of shipped as image files: the
// installer stays asset-free and every glyph can be recoloured per state.
enum class Glyph {
    Mic,
    MicOff,
    Headphones,
    HeadphonesOff,
    Gear,
    Hash,
    Speaker,
    Monitor,
    Broadcast,
    Hangup,
    Plus,
    Send,
    ChevronDown,
    Users,
    Camera,
    Restart,
    Fullscreen,
    Pip,
};

[[nodiscard]] QPixmap pixmap(Glyph glyph, const QColor& color, int size = 18);
[[nodiscard]] QIcon icon(Glyph glyph, const QColor& color, int size = 18);

// Application badge: the accent square with a microphone, used as the window
// and tray icon. The muted variant greys the badge and crosses the microphone
// so the tray reflects the microphone state at a glance.
[[nodiscard]] QPixmap appIcon(int size = 64, bool muted = false);

// Round avatar with the participant's initials. `speaking` adds the green ring
// Discord uses while someone is talking.
[[nodiscard]] QPixmap avatar(const QString& name, int size = 32, bool speaking = false);

} // namespace vibez::ui::icons
