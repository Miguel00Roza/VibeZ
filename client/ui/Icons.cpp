#include "client/ui/Icons.hpp"

#include "client/ui/Theme.hpp"

#include <QGuiApplication>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>
#include <QScreen>

#include <cmath>

namespace vibez::ui::icons {
namespace {

// Every glyph is designed on a 24x24 grid and scaled to the requested size.
constexpr qreal kGrid = 24.0;

qreal DevicePixelRatio() {
    if (QScreen* screen = QGuiApplication::primaryScreen()) return screen->devicePixelRatio();
    return 1.0;
}

void DrawMic(QPainter& painter, const QColor& color, const qreal width) {
    QPen pen(color, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
    painter.drawRoundedRect(QRectF(9.0, 2.5, 6.0, 10.0), 3.0, 3.0);
    painter.drawArc(QRectF(6.0, 8.0, 12.0, 10.0), 180 * 16, 180 * 16);
    painter.drawLine(QPointF(12.0, 18.0), QPointF(12.0, 21.5));
    painter.drawLine(QPointF(8.5, 21.5), QPointF(15.5, 21.5));
}

void DrawHeadphones(QPainter& painter, const QColor& color, const qreal width) {
    QPen pen(color, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
    painter.drawArc(QRectF(4.0, 5.0, 16.0, 16.0), 0, 180 * 16);
    painter.setBrush(color);
    painter.setPen(Qt::NoPen);
    painter.drawRoundedRect(QRectF(3.0, 12.5, 4.5, 7.0), 2.2, 2.2);
    painter.drawRoundedRect(QRectF(16.5, 12.5, 4.5, 7.0), 2.2, 2.2);
}

void DrawHeadphonesOff(QPainter& painter, const QColor& color, const qreal width) {
    DrawHeadphones(painter, color, width);
    QPen slash(color, width + 0.2, Qt::SolidLine, Qt::RoundCap);
    painter.setPen(slash);
    painter.setBrush(Qt::NoBrush);
    painter.drawLine(QPointF(4.5, 19.5), QPointF(19.5, 4.5));
}

void DrawGear(QPainter& painter, const QColor& color, const qreal width) {
    QPen pen(color, width, Qt::SolidLine, Qt::RoundCap);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
    painter.drawEllipse(QPointF(12.0, 12.0), 6.4, 6.4);
    painter.drawEllipse(QPointF(12.0, 12.0), 2.6, 2.6);
    for (int step = 0; step < 8; ++step) {
        const qreal angle = static_cast<qreal>(step) * 3.14159265358979323846 / 4.0;
        const QPointF from(12.0 + std::cos(angle) * 6.4, 12.0 + std::sin(angle) * 6.4);
        const QPointF to(12.0 + std::cos(angle) * 9.4, 12.0 + std::sin(angle) * 9.4);
        painter.drawLine(from, to);
    }
    painter.setBrush(color);
    painter.setPen(Qt::NoPen);
    painter.drawEllipse(QPointF(12.0, 12.0), 1.4, 1.4);
}

void DrawHash(QPainter& painter, const QColor& color, const qreal width) {
    QPen pen(color, width, Qt::SolidLine, Qt::RoundCap);
    painter.setPen(pen);
    painter.drawLine(QPointF(9.5, 4.0), QPointF(7.5, 20.0));
    painter.drawLine(QPointF(16.5, 4.0), QPointF(14.5, 20.0));
    painter.drawLine(QPointF(4.5, 9.0), QPointF(20.0, 9.0));
    painter.drawLine(QPointF(4.0, 15.0), QPointF(19.5, 15.0));
}

void DrawSpeaker(QPainter& painter, const QColor& color, const qreal width) {
    QPen pen(color, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    painter.setPen(pen);
    painter.setBrush(color);
    QPainterPath body;
    body.moveTo(3.5, 9.0);
    body.lineTo(7.5, 9.0);
    body.lineTo(12.5, 5.0);
    body.lineTo(12.5, 19.0);
    body.lineTo(7.5, 15.0);
    body.lineTo(3.5, 15.0);
    body.closeSubpath();
    painter.drawPath(body);
    painter.setBrush(Qt::NoBrush);
    painter.drawArc(QRectF(11.0, 7.5, 8.0, 9.0), -60 * 16, 120 * 16);
    painter.drawArc(QRectF(11.0, 4.5, 12.0, 15.0), -55 * 16, 110 * 16);
}

void DrawMonitor(QPainter& painter, const QColor& color, const qreal width) {
    QPen pen(color, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
    painter.drawRoundedRect(QRectF(3.0, 4.5, 18.0, 12.5), 2.0, 2.0);
    painter.drawLine(QPointF(12.0, 17.0), QPointF(12.0, 20.0));
    painter.drawLine(QPointF(8.0, 20.5), QPointF(16.0, 20.5));
}

void DrawHangup(QPainter& painter, const QColor& color, const qreal width) {
    QPen pen(color, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
    // Handset lying down: a wide arc with the two ends turned downwards.
    painter.drawArc(QRectF(3.0, 8.0, 18.0, 12.0), 25 * 16, 130 * 16);
    painter.drawLine(QPointF(4.6, 13.4), QPointF(3.4, 18.0));
    painter.drawLine(QPointF(19.4, 13.4), QPointF(20.6, 18.0));
}

void DrawPlus(QPainter& painter, const QColor& color, const qreal width) {
    QPen pen(color, width, Qt::SolidLine, Qt::RoundCap);
    painter.setPen(pen);
    painter.drawLine(QPointF(12.0, 5.0), QPointF(12.0, 19.0));
    painter.drawLine(QPointF(5.0, 12.0), QPointF(19.0, 12.0));
}

void DrawSend(QPainter& painter, const QColor& color, const qreal width) {
    QPen pen(color, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
    QPainterPath plane;
    plane.moveTo(3.5, 12.0);
    plane.lineTo(20.5, 4.5);
    plane.lineTo(13.0, 20.5);
    plane.lineTo(10.5, 13.5);
    plane.closeSubpath();
    painter.drawPath(plane);
    painter.drawLine(QPointF(10.5, 13.5), QPointF(20.5, 4.5));
}

void DrawChevron(QPainter& painter, const QColor& color, const qreal width) {
    QPen pen(color, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
    QPainterPath arrow;
    arrow.moveTo(6.5, 9.5);
    arrow.lineTo(12.0, 15.0);
    arrow.lineTo(17.5, 9.5);
    painter.drawPath(arrow);
}

void DrawUsers(QPainter& painter, const QColor& color, const qreal width) {
    QPen pen(color, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
    painter.drawEllipse(QPointF(9.0, 9.0), 3.4, 3.4);
    painter.drawArc(QRectF(3.0, 13.5, 12.0, 10.0), 0, 180 * 16);
    painter.drawEllipse(QPointF(16.6, 9.6), 2.6, 2.6);
    painter.drawArc(QRectF(13.4, 14.2, 8.6, 8.0), 0, 120 * 16);
}

void DrawCamera(QPainter& painter, const QColor& color, const qreal width) {
    QPen pen(color, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
    painter.drawRoundedRect(QRectF(3.0, 7.0, 12.5, 10.0), 2.0, 2.0);
    QPainterPath lens;
    lens.moveTo(15.5, 11.0);
    lens.lineTo(20.5, 8.0);
    lens.lineTo(20.5, 16.0);
    lens.lineTo(15.5, 13.0);
    lens.closeSubpath();
    painter.drawPath(lens);
}

void DrawRestart(QPainter& painter, const QColor& color, const qreal width) {
    QPen pen(color, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
    painter.drawArc(QRectF(4.0, 4.0, 16.0, 16.0), 45 * 16, 280 * 16);
    QPainterPath head;
    head.moveTo(17.4, 3.4);
    head.lineTo(20.6, 7.6);
    head.lineTo(15.8, 8.6);
    painter.drawPath(head);
}

void DrawBroadcast(QPainter& painter, const QColor& color, const qreal width) {
    QPen pen(color, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
    painter.drawRoundedRect(QRectF(3.0, 4.5, 18.0, 12.5), 2.0, 2.0);
    painter.drawLine(QPointF(12.0, 17.0), QPointF(12.0, 20.0));
    QPainterPath arrow;
    arrow.moveTo(12.0, 8.0);
    arrow.lineTo(12.0, 14.0);
    arrow.moveTo(9.2, 10.6);
    arrow.lineTo(12.0, 7.8);
    arrow.lineTo(14.8, 10.6);
    painter.drawPath(arrow);
}

void DrawFullscreen(QPainter& painter, const QColor& color, const qreal width) {
    QPen pen(color, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
    // Four corner brackets, the standard "enter full screen" mark.
    const qreal inset = 4.0;
    const qreal arm = 5.0;
    const qreal far = kGrid - inset;
    painter.drawLine(QPointF(inset, inset + arm), QPointF(inset, inset));
    painter.drawLine(QPointF(inset, inset), QPointF(inset + arm, inset));
    painter.drawLine(QPointF(far - arm, inset), QPointF(far, inset));
    painter.drawLine(QPointF(far, inset), QPointF(far, inset + arm));
    painter.drawLine(QPointF(inset, far - arm), QPointF(inset, far));
    painter.drawLine(QPointF(inset, far), QPointF(inset + arm, far));
    painter.drawLine(QPointF(far - arm, far), QPointF(far, far));
    painter.drawLine(QPointF(far, far), QPointF(far, far - arm));
}

void DrawPip(QPainter& painter, const QColor& color, const qreal width) {
    QPen pen(color, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
    painter.drawRoundedRect(QRectF(3.0, 5.0, 18.0, 14.0), 2.0, 2.0);
    // Inner frame in the lower-right corner.
    painter.drawRoundedRect(QRectF(12.0, 12.0, 7.0, 5.0), 1.2, 1.2);
}

} // namespace

QPixmap pixmap(const Glyph glyph, const QColor& color, const int size) {
    const qreal ratio = DevicePixelRatio();
    QPixmap canvas(static_cast<int>(size * ratio), static_cast<int>(size * ratio));
    canvas.setDevicePixelRatio(ratio);
    canvas.fill(Qt::transparent);

    QPainter painter(&canvas);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.scale(static_cast<qreal>(size) / kGrid, static_cast<qreal>(size) / kGrid);
    const qreal width = 1.9;
    switch (glyph) {
    case Glyph::Mic: DrawMic(painter, color, width); break;
    case Glyph::MicOff: {
        DrawMic(painter, color, width);
        QPen slash(color, width + 0.2, Qt::SolidLine, Qt::RoundCap);
        painter.setPen(slash);
        painter.drawLine(QPointF(4.0, 20.0), QPointF(20.0, 4.0));
        break;
    }
    case Glyph::Headphones: DrawHeadphones(painter, color, width); break;
    case Glyph::HeadphonesOff: DrawHeadphonesOff(painter, color, width); break;
    case Glyph::Gear: DrawGear(painter, color, width); break;
    case Glyph::Hash: DrawHash(painter, color, width); break;
    case Glyph::Speaker: DrawSpeaker(painter, color, width); break;
    case Glyph::Monitor: DrawMonitor(painter, color, width); break;
    case Glyph::Broadcast: DrawBroadcast(painter, color, width); break;
    case Glyph::Hangup: DrawHangup(painter, color, width); break;
    case Glyph::Plus: DrawPlus(painter, color, width); break;
    case Glyph::Send: DrawSend(painter, color, width); break;
    case Glyph::ChevronDown: DrawChevron(painter, color, width); break;
    case Glyph::Users: DrawUsers(painter, color, width); break;
    case Glyph::Camera: DrawCamera(painter, color, width); break;
    case Glyph::Restart: DrawRestart(painter, color, width); break;
    case Glyph::Fullscreen: DrawFullscreen(painter, color, width); break;
    case Glyph::Pip: DrawPip(painter, color, width); break;
    }
    painter.end();
    return canvas;
}

QIcon icon(const Glyph glyph, const QColor& color, const int size) {
    return QIcon(pixmap(glyph, color, size));
}

QPixmap appIcon(const int size, const bool muted) {
    const qreal ratio = DevicePixelRatio();
    QPixmap canvas(static_cast<int>(size * ratio), static_cast<int>(size * ratio));
    canvas.setDevicePixelRatio(ratio);
    canvas.fill(Qt::transparent);

    QPainter painter(&canvas);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.scale(static_cast<qreal>(size) / kGrid, static_cast<qreal>(size) / kGrid);

    // Rounded badge: the icon has to stay readable on both light and dark tray
    // backgrounds, so it is a solid plate instead of a bare glyph.
    QLinearGradient badge(0.0, 0.0, 0.0, kGrid);
    if (muted) {
        badge.setColorAt(0.0, QColor(QStringLiteral("#5c6070")));
        badge.setColorAt(1.0, QColor(QStringLiteral("#3a3d47")));
    } else {
        const QColor accent = theme::accentColor();
        badge.setColorAt(0.0, accent);
        badge.setColorAt(1.0, accent.darker(118));
    }
    painter.setPen(Qt::NoPen);
    painter.setBrush(badge);
    painter.drawRoundedRect(QRectF(1.0, 1.0, 22.0, 22.0), 6.5, 6.5);

    painter.save();
    // Centre the 24x24 microphone glyph inside the badge at 68%.
    painter.translate(kGrid * 0.16, kGrid * 0.16);
    painter.scale(0.68, 0.68);
    DrawMic(painter, QColor(QStringLiteral("#ffffff")), 3.0);
    painter.restore();

    if (muted) {
        QPen slash(QColor(theme::kRed), 2.6, Qt::SolidLine, Qt::RoundCap);
        painter.setPen(slash);
        painter.setBrush(Qt::NoBrush);
        painter.drawLine(QPointF(6.2, 18.2), QPointF(18.2, 5.8));
    }

    painter.end();
    return canvas;
}

QPixmap avatar(const QString& name, const int size, const bool speaking) {
    const qreal ratio = DevicePixelRatio();
    QPixmap canvas(static_cast<int>(size * ratio), static_cast<int>(size * ratio));
    canvas.setDevicePixelRatio(ratio);
    canvas.fill(Qt::transparent);

    QPainter painter(&canvas);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.scale(ratio, ratio);

    const qreal ring = speaking ? 2.0 : 0.0;
    const QRectF circle(ring, ring, size - ring * 2.0, size - ring * 2.0);
    if (speaking) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(theme::kGreen));
        painter.drawEllipse(QRectF(0.0, 0.0, size, size));
    }

    painter.setPen(Qt::NoPen);
    painter.setBrush(theme::avatarColor(name));
    painter.drawEllipse(circle);

    QFont font = painter.font();
    font.setPixelSize(static_cast<int>(size * (name.size() > 2 ? 0.36 : 0.40)));
    font.setWeight(QFont::DemiBold);
    painter.setFont(font);
    painter.setPen(QColor(QStringLiteral("#ffffff")));
    painter.drawText(circle, Qt::AlignCenter, theme::initials(name));
    painter.end();
    return canvas;
}

} // namespace vibez::ui::icons
