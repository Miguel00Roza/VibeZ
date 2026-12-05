#include "client/ui/ScreenStage.hpp"

#include "client/ui/Theme.hpp"

#include <QCloseEvent>
#include <QCursor>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>
#include <QTimer>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace vibez::ui {
namespace {

constexpr qreal kRadius = 8.0;
constexpr qreal kMinZoom = 0.5;
constexpr qreal kMaxZoom = 4.0;

} // namespace

ScreenStage::ScreenStage(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("screenStage"));
    setMinimumHeight(180);
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    setFocusPolicy(Qt::StrongFocus);
    setPlaceholder(QStringLiteral("Nenhuma tela sendo recebida.\nEscolha \"Compartilhar\" para transmitir a sua."));
}

void ScreenStage::setFrame(const QImage& frame) {
    if (frame.isNull()) return;
    image_ = frame;
    clampPan();
    update();
}

void ScreenStage::clearFrame(const QString& placeholder) {
    image_ = {};
    pan_ = {};
    panning_ = false;
    if (!placeholder.isEmpty()) placeholder_ = placeholder;
    update();
}

void ScreenStage::setPlaceholder(const QString& text) {
    placeholder_ = text;
    if (image_.isNull()) update();
}

bool ScreenStage::hasFrame() const { return !image_.isNull(); }

const QImage& ScreenStage::frame() const { return image_; }

ScreenStage::Mode ScreenStage::mode() const { return mode_; }

void ScreenStage::setMode(const Mode mode) {
    if (mode_ == mode) return;
    mode_ = mode;
    pan_ = {};
    panning_ = false;
    update();
}

qreal ScreenStage::zoom() const { return zoom_; }

void ScreenStage::setZoom(const qreal zoom) {
    const qreal clamped = std::clamp(zoom, kMinZoom, kMaxZoom);
    if (std::abs(clamped - zoom_) < 0.001) return;
    zoom_ = clamped;
    clampPan();
    update();
}

void ScreenStage::resetZoom() {
    pan_ = {};
    setZoom(1.0);
    update();
}

void ScreenStage::setPanningEnabled(const bool enabled) {
    panningEnabled_ = enabled;
    if (!enabled) {
        panning_ = false;
        unsetCursor();
    }
}

bool ScreenStage::panningEnabled() const { return panningEnabled_; }

QPointF ScreenStage::panOffset() const { return pan_; }

QRectF ScreenStage::scaledRect() const {
    if (image_.isNull()) return {};
    const qreal ratio = image_.devicePixelRatio() > 0.0 ? image_.devicePixelRatio() : 1.0;
    const QSizeF native(image_.width() / ratio, image_.height() / ratio);
    if (native.isEmpty()) return {};

    QSizeF target;
    switch (mode_) {
    case Mode::Fit: {
        const qreal scale = std::min(width() / native.width(), height() / native.height());
        target = native * scale * zoom_;
        break;
    }
    case Mode::Fill: {
        const qreal scale = std::max(width() / native.width(), height() / native.height());
        target = native * scale * zoom_;
        break;
    }
    case Mode::Actual:
        target = native * zoom_;
        break;
    }
    return QRectF(QPointF((width() - target.width()) / 2.0, (height() - target.height()) / 2.0), target);
}

void ScreenStage::clampPan() {
    const QRectF scaled = scaledRect();
    const qreal limitX = std::max(0.0, (scaled.width() - width()) / 2.0);
    const qreal limitY = std::max(0.0, (scaled.height() - height()) / 2.0);
    pan_.setX(std::clamp(pan_.x(), -limitX, limitX));
    pan_.setY(std::clamp(pan_.y(), -limitY, limitY));
}

void ScreenStage::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform, true);

    const QRectF bounds = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    QPainterPath clip;
    clip.addRoundedRect(bounds, kRadius, kRadius);
    painter.setClipPath(clip);
    painter.fillPath(clip, QColor(QStringLiteral("#111214")));

    if (image_.isNull()) {
        painter.setPen(QColor(theme::kMutedDim));
        painter.drawText(rect().adjusted(16, 16, -16, -16), Qt::AlignCenter | Qt::TextWordWrap, placeholder_);
        return;
    }

    const QRectF target = scaledRect();
    if (target.isEmpty()) return;
    painter.drawImage(target.translated(pan_), image_);

    // Hairline border keeps the picture delimited on dark backgrounds and gives
    // the picture-in-picture window a visible edge.
    painter.setClipping(false);
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(QColor(theme::kBorder), 1.0));
    painter.drawRoundedRect(bounds, kRadius, kRadius);
}

void ScreenStage::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && hasFrame()) {
        emit doubleClicked();
        event->accept();
        return;
    }
    QWidget::mouseDoubleClickEvent(event);
}

void ScreenStage::mousePressEvent(QMouseEvent* event) {
    const QRectF scaled = scaledRect();
    const bool overflow = scaled.width() > width() + 1.0 || scaled.height() > height() + 1.0;
    if (panningEnabled_ && event->button() == Qt::LeftButton && hasFrame() && overflow) {
        panning_ = true;
        lastMouse_ = event->position().toPoint();
        setCursor(Qt::ClosedHandCursor);
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void ScreenStage::mouseMoveEvent(QMouseEvent* event) {
    if (panning_ && (event->buttons() & Qt::LeftButton)) {
        const QPoint position = event->position().toPoint();
        pan_ += QPointF(position - lastMouse_);
        lastMouse_ = position;
        clampPan();
        update();
        event->accept();
        return;
    }
    QWidget::mouseMoveEvent(event);
}

void ScreenStage::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && panning_) {
        panning_ = false;
        unsetCursor();
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

void ScreenStage::wheelEvent(QWheelEvent* event) {
    if (!hasFrame() || event->angleDelta().y() == 0) {
        QWidget::wheelEvent(event);
        return;
    }
    const qreal factor = std::pow(1.0015, static_cast<qreal>(event->angleDelta().y()));
    setZoom(zoom_ * factor);
    event->accept();
}

StageWindow::StageWindow(const Role role, QWidget* parent) : QWidget(parent), role_(role) {
    setObjectName(role == Role::FullScreen ? QStringLiteral("stageFullScreen") : QStringLiteral("stagePip"));

    if (role == Role::FullScreen) {
        setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
        setWindowTitle(QStringLiteral("VibeZ — tela compartilhada"));
        setStyleSheet(QStringLiteral("background: #000000;"));
    } else {
        setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
        setAttribute(Qt::WA_TranslucentBackground, true);
        setWindowTitle(QStringLiteral("VibeZ — janela flutuante"));
        setToolTip(QStringLiteral("Arraste para mover, duplo clique para voltar."));
    }

    setAttribute(Qt::WA_DeleteOnClose, false);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    stage_ = new ScreenStage(this);
    stage_->setMode(ScreenStage::Mode::Fit);
    if (role == Role::Pip) stage_->setPanningEnabled(false);
    layout->addWidget(stage_);

    if (role == Role::FullScreen) {
        // A small hint that disappears on its own; the black stage is otherwise
        // pure picture.
        hint_ = new QLabel(QStringLiteral("Esc para sair  •  F11 para voltar"), this);
        hint_->setObjectName(QStringLiteral("stageHint"));
        hint_->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        hint_->setStyleSheet(QStringLiteral(
            "background: rgba(17, 18, 20, 190); color: #b5bac1; border-radius: 12px; padding: 6px 14px;"));
        hint_->adjustSize();
        hint_->hide();
    }

    connect(stage_, &ScreenStage::doubleClicked, this, [this] {
        if (role_ == Role::Pip) dismiss();
    });
}

ScreenStage* StageWindow::stage() const { return stage_; }

void StageWindow::present() {
    if (role_ == Role::FullScreen) {
        QScreen* screen = QGuiApplication::screenAt(QCursor::pos());
        if (!screen) screen = QGuiApplication::primaryScreen();
        if (screen) {
            setGeometry(screen->geometry());
            showFullScreen();
        } else {
            showFullScreen();
        }
        raise();
        activateWindow();
        stage_->setFocus(Qt::OtherFocusReason);
    } else {
        const QSize size(480, 270);
        QScreen* screen = QGuiApplication::primaryScreen();
        const QRect available = screen ? screen->availableGeometry() : QRect(0, 0, 1280, 720);
        resize(size);
        move(available.right() - size.width() - 24, available.bottom() - size.height() - 24);
        show();
        raise();
    }
}

void StageWindow::dismiss() { close(); }

void StageWindow::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape || event->key() == Qt::Key_F11) {
        dismiss();
        event->accept();
        return;
    }
    switch (event->key()) {
    case Qt::Key_Plus:
    case Qt::Key_Equal:
        stage_->setZoom(stage_->zoom() * 1.25);
        event->accept();
        return;
    case Qt::Key_Minus:
        stage_->setZoom(stage_->zoom() / 1.25);
        event->accept();
        return;
    case Qt::Key_0:
        stage_->resetZoom();
        event->accept();
        return;
    default:
        break;
    }
    QWidget::keyPressEvent(event);
}

void StageWindow::closeEvent(QCloseEvent* event) {
    emit dismissed();
    QWidget::closeEvent(event);
}

void StageWindow::mousePressEvent(QMouseEvent* event) {
    if (role_ == Role::Pip && event->button() == Qt::LeftButton) {
        dragging_ = true;
        dragOffset_ = event->globalPosition().toPoint() - frameGeometry().topLeft();
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void StageWindow::mouseMoveEvent(QMouseEvent* event) {
    if (role_ == Role::Pip && dragging_ && (event->buttons() & Qt::LeftButton)) {
        move(event->globalPosition().toPoint() - dragOffset_);
        event->accept();
        return;
    }
    QWidget::mouseMoveEvent(event);
}

void StageWindow::mouseReleaseEvent(QMouseEvent* event) {
    if (role_ == Role::Pip && event->button() == Qt::LeftButton) dragging_ = false;
    QWidget::mouseReleaseEvent(event);
}

void StageWindow::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    if (hint_) {
        hint_->move((width() - hint_->width()) / 2, 18);
        hint_->show();
        // Auto-hide the hint so it never competes with the shared screen.
        QTimer::singleShot(2500, hint_, &QWidget::hide);
    }
}

} // namespace vibez::ui
