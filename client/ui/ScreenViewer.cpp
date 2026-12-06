#include "client/ui/ScreenViewer.hpp"

#include "client/ui/Icons.hpp"
#include "client/ui/Theme.hpp"

#include <QCloseEvent>
#include <QComboBox>
#include <QCursor>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPushButton>
#include <QScreen>
#include <QSignalBlocker>
#include <QSlider>
#include <QVBoxLayout>

#include <algorithm>

namespace vibez::ui {
namespace {

QPushButton* IconButton(const QString& tooltip, const icons::Glyph glyph,
                        const QColor& color = QColor(theme::kMuted)) {
    auto* button = new QPushButton;
    button->setObjectName(QStringLiteral("iconButton"));
    button->setIcon(icons::icon(glyph, color, 18));
    button->setIconSize(QSize(18, 18));
    button->setFixedSize(30, 30);
    button->setToolTip(tooltip);
    button->setAccessibleName(tooltip);
    button->setCursor(Qt::PointingHandCursor);
    return button;
}

} // namespace

ScreenViewer::ScreenViewer(QWidget* parent) : QWidget(parent, Qt::Window) {
    setObjectName(QStringLiteral("streamViewer"));
    setWindowTitle(QStringLiteral("VibeZ — transmissão"));
    setAttribute(Qt::WA_DeleteOnClose, false);
    setMinimumSize(560, 360);
    resize(1100, 680);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* bar = new QWidget;
    bar->setObjectName(QStringLiteral("viewerBar"));
    bar->setAttribute(Qt::WA_StyledBackground, true);
    auto* barLayout = new QHBoxLayout(bar);
    barLayout->setContentsMargins(12, 8, 12, 8);
    barLayout->setSpacing(8);

    liveBadge_ = new QLabel(QStringLiteral("AO VIVO"));
    liveBadge_->setObjectName(QStringLiteral("liveBadge"));
    title_ = new QLabel(QStringLiteral("Transmissão"));
    title_->setObjectName(QStringLiteral("viewerTitle"));

    sharerBox_ = new QComboBox;
    sharerBox_->setObjectName(QStringLiteral("sharerCombo"));
    sharerBox_->setMinimumWidth(180);
    sharerBox_->setToolTip(QStringLiteral("Escolher quem está compartilhando"));
    sharerBox_->setVisible(false);

    const auto makeModeButton = [this, barLayout](const QString& text, const QString& tooltip) {
        auto* button = new QPushButton(text);
        button->setObjectName(QStringLiteral("ghostButton"));
        button->setCheckable(true);
        button->setToolTip(tooltip);
        button->setCursor(Qt::PointingHandCursor);
        button->setFixedHeight(26);
        barLayout->addWidget(button);
        return button;
    };

    fitButton_ = makeModeButton(QStringLiteral("Ajustar"), QStringLiteral("Ajustar (F): a tela inteira cabe na janela"));
    fillButton_ = makeModeButton(QStringLiteral("Preencher"),
                                 QStringLiteral("Preencher (M): ocupa a janela, cortando as bordas"));
    actualButton_ = makeModeButton(QStringLiteral("1:1"), QStringLiteral("Tamanho real, sem escala"));

    keyframeButton_ = IconButton(QStringLiteral("Pedir um quadro-chave (R)"), icons::Glyph::Camera);
    recordButton_ = new QPushButton(QStringLiteral("● Gravar"));
    recordButton_->setObjectName(QStringLiteral("ghostButton"));
    recordButton_->setCheckable(true);
    recordButton_->setToolTip(QStringLiteral("Gravar esta transmissão em MP4"));
    recordButton_->setCursor(Qt::PointingHandCursor);
    recordButton_->setFixedHeight(26);
    pipButton_ = IconButton(QStringLiteral("Janela flutuante (P)"), icons::Glyph::Pip);
    fullScreenButton_ = IconButton(QStringLiteral("Tela cheia (F11)"), icons::Glyph::Fullscreen);

    closeButton_ = new QPushButton(QStringLiteral("Fechar"));
    closeButton_->setObjectName(QStringLiteral("ghostButton"));
    closeButton_->setToolTip(QStringLiteral("Fechar o visualizador (Esc)"));
    closeButton_->setCursor(Qt::PointingHandCursor);
    closeButton_->setFixedHeight(26);

    barLayout->addWidget(liveBadge_);
    barLayout->addWidget(title_);
    barLayout->addWidget(sharerBox_, 0);
    barLayout->addStretch(1);
    barLayout->addWidget(keyframeButton_);
    barLayout->addWidget(recordButton_);
    barLayout->addWidget(fitButton_);
    barLayout->addWidget(fillButton_);
    barLayout->addWidget(actualButton_);
    barLayout->addWidget(pipButton_);
    barLayout->addWidget(fullScreenButton_);
    barLayout->addWidget(closeButton_);
    layout->addWidget(bar);

    stage_ = new ScreenStage(this);
    stage_->setMinimumHeight(200);
    stage_->setPlaceholder(QStringLiteral("Aguardando o primeiro quadro da transmissão…"));
    layout->addWidget(stage_, 1);

    auto* footer = new QWidget;
    footer->setObjectName(QStringLiteral("viewerFooter"));
    footer->setAttribute(Qt::WA_StyledBackground, true);
    auto* footerLayout = new QHBoxLayout(footer);
    footerLayout->setContentsMargins(12, 6, 12, 6);
    footerLayout->setSpacing(8);

    auto* hint = new QLabel(QStringLiteral("Role para ampliar  •  arraste para mover  •  duplo clique para tela cheia"));
    hint->setObjectName(QStringLiteral("hint"));
    auto* volumeIcon = new QLabel;
    volumeIcon->setPixmap(icons::pixmap(icons::Glyph::Speaker, QColor(theme::kMutedDim), 14));
    auto* volumeTitle = new QLabel(QStringLiteral("Som da tela"));
    volumeTitle->setObjectName(QStringLiteral("hint"));
    volumeLabel_ = new QLabel(QStringLiteral("100%"));
    volumeLabel_->setObjectName(QStringLiteral("hint"));
    volume_ = new QSlider(Qt::Horizontal);
    volume_->setRange(0, 150);
    volume_->setValue(100);
    volume_->setFixedWidth(160);
    volume_->setToolTip(QStringLiteral("Volume do som do computador de quem transmite"));

    footerLayout->addWidget(hint, 0);
    footerLayout->addStretch(1);
    footerLayout->addWidget(volumeIcon);
    footerLayout->addWidget(volumeTitle);
    footerLayout->addWidget(volume_);
    footerLayout->addWidget(volumeLabel_);
    layout->addWidget(footer);

    connect(stage_, &ScreenStage::doubleClicked, this, &ScreenViewer::fullScreenRequested);
    connect(closeButton_, &QPushButton::clicked, this, &QWidget::close);
    connect(keyframeButton_, &QPushButton::clicked, this,
            [this] { emit keyframeRequested(activeId_); });
    connect(recordButton_, &QPushButton::clicked, this,
            [this](const bool checked) { emit recordToggled(checked); });
    connect(pipButton_, &QPushButton::clicked, this, &ScreenViewer::pipRequested);
    connect(fullScreenButton_, &QPushButton::clicked, this, &ScreenViewer::fullScreenRequested);
    connect(sharerBox_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) {
        if (syncing_) return;
        const quint32 id = sharerBox_->currentData().toUInt();
        if (id != 0 && id != activeId_) emit sharerSelected(id);
    });
    connect(volume_, &QSlider::valueChanged, this, [this](const int percent) {
        volumeLabel_->setText(QStringLiteral("%1%").arg(percent));
        if (activeId_ != 0) emit screenVolumeChanged(activeId_, percent);
    });
    connect(volume_, &QSlider::sliderReleased, this, &ScreenViewer::volumeCommitted);

    const auto chooseMode = [this](const ScreenStage::Mode mode) {
        setMode(mode);
        emit modeChanged(mode);
    };
    connect(fitButton_, &QPushButton::clicked, this, [chooseMode] { chooseMode(ScreenStage::Mode::Fit); });
    connect(fillButton_, &QPushButton::clicked, this, [chooseMode] { chooseMode(ScreenStage::Mode::Fill); });
    connect(actualButton_, &QPushButton::clicked, this, [chooseMode] { chooseMode(ScreenStage::Mode::Actual); });

    refreshControls();
}

void ScreenViewer::setSharers(const QVector<Sharer>& sharers, const quint32 activeId) {
    sharers_ = sharers;
    activeId_ = activeId;

    syncing_ = true;
    sharerBox_->clear();
    for (const auto& sharer : sharers_) {
        sharerBox_->addItem(sharer.name, sharer.id);
    }
    syncSharerSelection();
    syncing_ = false;

    sharerBox_->setVisible(sharers_.size() > 1);
    refreshControls();
}

void ScreenViewer::setActive(const quint32 id, const QString& name) {
    activeId_ = id;
    const QString title = name.isEmpty() ? QStringLiteral("Transmissão") : QStringLiteral("Tela de %1").arg(name);
    title_->setText(title);
    setWindowTitle(QStringLiteral("VibeZ — ") + title);
    syncing_ = true;
    syncSharerSelection();
    syncing_ = false;
    refreshControls();
}

void ScreenViewer::syncSharerSelection() {
    const int index = sharerBox_->findData(activeId_);
    if (index >= 0) sharerBox_->setCurrentIndex(index);
}

void ScreenViewer::setFrame(const QImage& image) {
    stage_->setFrame(image);
    refreshControls();
}

void ScreenViewer::clearFrame(const QString& message) {
    stage_->clearFrame(message);
    refreshControls();
}

void ScreenViewer::setMode(const ScreenStage::Mode mode) {
    stage_->setMode(mode);
    refreshControls();
}

void ScreenViewer::setScreenVolume(const int percent) {
    const QSignalBlocker blocker(volume_);
    volume_->setValue(percent);
    volumeLabel_->setText(QStringLiteral("%1%").arg(percent));
}

void ScreenViewer::setFullScreenActive(const bool active) {
    fullScreenActive_ = active;
    refreshControls();
}

void ScreenViewer::setPipActive(const bool active) {
    pipActive_ = active;
    refreshControls();
}

void ScreenViewer::setRecordingActive(const bool active) {
    if (recordButton_ == nullptr) return;
    const QSignalBlocker blocker(recordButton_);
    recordButton_->setChecked(active);
    recordButton_->setText(active ? QStringLiteral("■ Parar") : QStringLiteral("● Gravar"));
    recordButton_->setToolTip(active ? QStringLiteral("Parar a gravação em MP4")
                                     : QStringLiteral("Gravar esta transmissão em MP4"));
    recordButton_->setStyleSheet(active ? QStringLiteral("color:#f23f43;font-weight:700;")
                                        : QString());
}

void ScreenViewer::refreshControls() {
    const auto mode = stage_->mode();
    fitButton_->setChecked(mode == ScreenStage::Mode::Fit);
    fillButton_->setChecked(mode == ScreenStage::Mode::Fill);
    actualButton_->setChecked(mode == ScreenStage::Mode::Actual);

    const bool live = stage_->hasFrame();
    keyframeButton_->setEnabled(activeId_ != 0);
    recordButton_->setEnabled(activeId_ != 0 && live);
    pipButton_->setEnabled(activeId_ != 0 && live);
    fullScreenButton_->setEnabled(activeId_ != 0 && live);
    pipButton_->setChecked(pipActive_);
    fullScreenButton_->setChecked(fullScreenActive_);
}

ScreenStage* ScreenViewer::stage() const { return stage_; }

quint32 ScreenViewer::activeId() const { return activeId_; }

ScreenStage::Mode ScreenViewer::mode() const { return stage_->mode(); }

bool ScreenViewer::hasFrame() const { return stage_->hasFrame(); }

void ScreenViewer::present() {
    QScreen* screen = QGuiApplication::screenAt(QCursor::pos());
    if (!screen) screen = QGuiApplication::primaryScreen();
    const QRect available = screen ? screen->availableGeometry() : QRect(0, 0, 1440, 900);

    const int width = std::clamp(static_cast<int>(available.width() * 0.78), 720, 1280);
    const int height = std::clamp(static_cast<int>(width * 9 / 16) + 116, 480,
                                  static_cast<int>(available.height() * 0.9));
    resize(width, height);
    move(available.center() - QPoint(width / 2, height / 2));
    show();
    raise();
    activateWindow();
    stage_->setFocus(Qt::OtherFocusReason);
}

void ScreenViewer::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape) {
        close();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_F11) {
        emit fullScreenRequested();
        event->accept();
        return;
    }
    // Single-key shortcuts while the viewer has focus, like a video player.
    switch (event->key()) {
    case Qt::Key_F:
        setMode(ScreenStage::Mode::Fit);
        emit modeChanged(ScreenStage::Mode::Fit);
        event->accept();
        return;
    case Qt::Key_M:
        setMode(ScreenStage::Mode::Fill);
        emit modeChanged(ScreenStage::Mode::Fill);
        event->accept();
        return;
    case Qt::Key_P:
        emit pipRequested();
        event->accept();
        return;
    case Qt::Key_R:
        emit keyframeRequested(activeId_);
        event->accept();
        return;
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

void ScreenViewer::closeEvent(QCloseEvent* event) {
    emit dismissed();
    QWidget::closeEvent(event);
}

} // namespace vibez::ui
