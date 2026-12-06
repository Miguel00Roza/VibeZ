#include "client/ui/RegionSelector.hpp"

#include "client/capture/ScreenCapture.hpp"

#include <QGuiApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPen>
#include <QScreen>

#include <algorithm>
#include <cmath>

namespace vibez::ui {
namespace {

QRect VirtualDesktop() {
    QRect area;
    for (QScreen* screen : QGuiApplication::screens()) {
        if (screen == nullptr) continue;
        area = area.isNull() ? screen->geometry() : area.united(screen->geometry());
    }
    if (area.isNull()) {
        if (QScreen* primary = QGuiApplication::primaryScreen()) area = primary->geometry();
    }
    return area;
}

} // namespace

RegionSelector::RegionSelector(QWidget* parent) : QDialog(parent) {
    setWindowFlags(Qt::Dialog | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_DeleteOnClose, false);
    setMouseTracking(true);
    setCursor(Qt::CrossCursor);
    setWindowTitle(QStringLiteral("Selecionar região"));
    setGeometry(VirtualDesktop());
}

QRect RegionSelector::selectedRegion() const {
    if (selection_.isEmpty()) return {};
    const QRect local = selection_.normalized().intersected(rect());
    if (local.isEmpty()) return {};
    return local.translated(geometry().topLeft());
}

bool RegionSelector::ToRegionSource(const QRect& globalLogical, int& monitorIndex, QRect& region) {
    if (globalLogical.isEmpty()) return false;
    const QPoint center = globalLogical.center();
    QScreen* screen = nullptr;
    for (QScreen* candidate : QGuiApplication::screens()) {
        if (candidate != nullptr && candidate->geometry().contains(center)) {
            screen = candidate;
            break;
        }
    }
    if (screen == nullptr) screen = QGuiApplication::primaryScreen();
    if (screen == nullptr) return false;

    for (const auto& monitor : vibez::capture::ListMonitors()) {
        if (monitor.deviceName != screen->name()) continue;
        const QRect logical = screen->geometry();
        if (logical.isEmpty()) return false;
        const QRect local = globalLogical.translated(-logical.topLeft()).intersected(
            QRect(0, 0, logical.width(), logical.height()));
        if (local.isEmpty()) return false;
        // Mixed-DPI desktops report logical sizes to Qt but physical sizes to
        // the monitor enumeration; scale the selection back to physical pixels
        // so the WGC crop lands on the same area the user drew.
        const double scaleX = static_cast<double>(monitor.geometry.width()) / logical.width();
        const double scaleY = static_cast<double>(monitor.geometry.height()) / logical.height();
        QRect physical(
            static_cast<int>(std::lround(local.x() * scaleX)),
            static_cast<int>(std::lround(local.y() * scaleY)),
            static_cast<int>(std::lround(local.width() * scaleX)),
            static_cast<int>(std::lround(local.height() * scaleY)));
        physical &= QRect(0, 0, monitor.geometry.width(), monitor.geometry.height());
        if (physical.width() < 16 || physical.height() < 16) return false;
        monitorIndex = monitor.index;
        region = physical;
        return true;
    }
    return false;
}

void RegionSelector::paintEvent(QPaintEvent* /*event*/) {
    QPainter painter(this);
    painter.fillRect(rect(), QColor(8, 10, 16, 130));

    if (dragging_ && !selection_.isEmpty()) {
        const QRect area = selection_.normalized();
        // Cut a transparent hole so the desktop shows through at full colour.
        painter.setCompositionMode(QPainter::CompositionMode_Clear);
        painter.fillRect(area, Qt::transparent);
        painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
        painter.setPen(QPen(QColor(120, 200, 255), 2));
        painter.drawRect(area.adjusted(1, 1, -1, -1));
        const QSize size = area.size();
        const QString label = QStringLiteral("%1 × %2").arg(size.width()).arg(size.height());
        const QRect badge(area.left(), area.top() - 28, 120, 22);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(20, 24, 32, 220));
        painter.drawRoundedRect(badge.translated(0, area.top() > 30 ? 0 : 30), 6, 6);
        painter.setPen(QColor(235, 240, 250));
        painter.drawText(badge.translated(0, area.top() > 30 ? 0 : 30), Qt::AlignCenter, label);
    }

    const QString hint = QStringLiteral(
        "Arraste para selecionar a região  ·  Enter confirma  ·  Esc cancela");
    const QRect banner(0, 0, width(), 46);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(12, 15, 22, 215));
    painter.drawRect(banner);
    painter.setPen(QColor(235, 240, 250));
    QFont font = painter.font();
    font.setPointSizeF(11.0);
    font.setWeight(QFont::DemiBold);
    painter.setFont(font);
    painter.drawText(banner, Qt::AlignCenter, hint);
}

void RegionSelector::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::RightButton) {
        reject();
        return;
    }
    if (event->button() != Qt::LeftButton) return;
    dragging_ = true;
    origin_ = event->position().toPoint();
    current_ = origin_;
    selection_ = QRect(origin_, origin_);
    update();
}

void RegionSelector::mouseMoveEvent(QMouseEvent* event) {
    if (!dragging_) return;
    current_ = event->position().toPoint();
    selection_ = QRect(origin_, current_).normalized();
    update();
}

void RegionSelector::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton || !dragging_) return;
    dragging_ = false;
    current_ = event->position().toPoint();
    selection_ = QRect(origin_, current_).normalized().intersected(rect());
    if (selection_.width() < 16 || selection_.height() < 16) {
        selection_ = {};
        update();
        return;
    }
    update();
    accept();
}

void RegionSelector::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape) {
        reject();
        return;
    }
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        if (!selection_.isEmpty() && selection_.width() >= 16 && selection_.height() >= 16) {
            accept();
            return;
        }
    }
    QDialog::keyPressEvent(event);
}

} // namespace vibez::ui
