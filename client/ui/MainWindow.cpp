#include "client/ui/MainWindow.hpp"

#include "client/ui/ChatInput.hpp"
#include "client/ui/ChatRender.hpp"
#include "client/ui/Icons.hpp"
#include "client/ui/MemberList.hpp"
#include "client/ui/PresenceDiff.hpp"
#include "client/ui/ScreenStage.hpp"
#include "client/ui/ScreenViewer.hpp"
#include "client/ui/ShareDialog.hpp"
#include "client/ui/SessionController.hpp"
#include "client/ui/SettingsDialog.hpp"
#include "client/ui/Theme.hpp"
#include "client/ui/TrayController.hpp"
#include "client/update/UpdateInstaller.hpp"
#include "client/update/UpdateService.hpp"
#include "common/video/FrameCompare.hpp"
#include "common/net/H264Bitstream.hpp"
#include "VibeZVersion.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <QAbstractItemView>
#include <QAction>
#include <QApplication>
#include <QBuffer>
#include <QCheckBox>
#include <QComboBox>
#include <QBrush>
#include <QCloseEvent>
#include <QDebug>
#include <QDateTime>
#include <QFormLayout>
#include <QFrame>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QIcon>
#include <QImage>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QMetaObject>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProgressBar>
#include <QScrollArea>
#include <QScrollBar>
#include <QPixmap>
#include <QPushButton>
#include <QScreen>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QSlider>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStyle>
#include <QStringList>
#include <QTime>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <string>

using vibez::ui::MemberList;
using vibez::ui::MemberView;

namespace {

using vibez::client::ConnectionState;

// Wraps the decoder's BGRA buffer without another full-frame copy: QImage owns
// the vector through its cleanup callback and frees it with the last copy of
// the image. At 1080p this saves an 8 MB copy per decoded frame.
QImage ImageFromBgra(std::vector<std::uint8_t>&& pixels, const int width, const int height) {
    if (width <= 0 || height <= 0) return {};
    const auto stride = static_cast<qsizetype>(width) * 4;
    if (pixels.size() < static_cast<std::size_t>(stride) * static_cast<std::size_t>(height)) return {};
    auto storage = new std::vector<std::uint8_t>(std::move(pixels));
    return QImage(storage->data(), width, height, stride, QImage::Format_ARGB32,
                  [](void* info) { delete static_cast<std::vector<std::uint8_t>*>(info); }, storage);
}

// Materialises a GPU NV12 frame as a QImage. Only used off the hot path: the
// low-rate JPEG companion and the fallback when the encoder is unusable.
QImage ImageFromNv12(const vibez::capture::Nv12Frame& frame) {
    if (frame.Empty() || frame.stride < frame.width) return {};
    const auto needed = static_cast<std::size_t>(frame.stride) * static_cast<std::size_t>(frame.height) * 3 / 2;
    if (frame.bytes.size() < needed) return {};
    std::vector<std::uint8_t> bgra;
    vibez::video::Nv12ToBgra(frame.bytes.data(), frame.width, frame.height, frame.stride, bgra);
    return ImageFromBgra(std::move(bgra), frame.width, frame.height);
}

struct ComThreadScope {
    const HRESULT result{CoInitializeEx(nullptr, COINIT_MULTITHREADED)};
    ~ComThreadScope() {
        if (result == S_OK || result == S_FALSE) CoUninitialize();
    }
};

// Hotkey ids; any value works as long as it is unique for this thread while the
// window exists.
constexpr int kPushToTalkHotkeyId = 0x56425A31;
constexpr int kToggleMuteHotkeyId = 0x56425A32;
constexpr int kToggleDeafenHotkeyId = 0x56425A33;

// JPEG companion cadence. The browser and legacy clients need a smooth stream
// while a viewer is watching; when nobody consumes it we only send a token
// frame now and then so a share does not waste upload bandwidth.
constexpr int kCompanionActiveFps = 24;
constexpr int kCompanionIdleFps = 1;

// How often an unchanged screen is still sent. It keeps a late JPEG viewer and
// a decoder that lost sync covered without paying for an identical frame at
// the capture rate.
constexpr int kStaticRefreshMs = 2000;

QString StateText(const ConnectionState state) {
    switch (state) {
    case ConnectionState::Disconnected: return QStringLiteral("Desconectado");
    case ConnectionState::Connecting: return QStringLiteral("Conectando");
    case ConnectionState::Connected: return QStringLiteral("Conectado");
    case ConnectionState::Reconnecting: return QStringLiteral("Reconectando");
    }
    return QStringLiteral("Desconhecido");
}

const char* StateTextUtf8(const ConnectionState state) {
    switch (state) {
    case ConnectionState::Disconnected: return "desconectado";
    case ConnectionState::Connecting: return "conectando";
    case ConnectionState::Connected: return "conectado";
    case ConnectionState::Reconnecting: return "reconectando";
    }
    return "desconhecido";
}

QLabel* SectionLabel(const QString& text) {
    auto* label = new QLabel(text);
    label->setObjectName(QStringLiteral("sectionTitle"));
    return label;
}

QPushButton* IconButton(const std::string& tooltip, const vibez::ui::icons::Glyph glyph,
                        const QColor& color = QColor(vibez::ui::theme::kMuted)) {
    auto* button = new QPushButton;
    button->setObjectName(QStringLiteral("iconButton"));
    button->setIcon(vibez::ui::icons::icon(glyph, color, 18));
    button->setIconSize(QSize(18, 18));
    button->setFixedSize(32, 32);
    button->setToolTip(QString::fromStdString(tooltip));
    // Icon-only buttons need an accessible name for screen readers (and for
    // UI automation): the tooltip is the only human-readable label they have.
    button->setAccessibleName(button->toolTip());
    button->setCursor(Qt::PointingHandCursor);
    return button;
}

QFrame* VerticalSeparator() {
    auto* line = new QFrame;
    line->setObjectName(QStringLiteral("railSeparator"));
    line->setFixedSize(1, 20);
    return line;
}

// The stage mode is stored by name in VibeZ.ini so the file stays readable and
// a hand-edited value cannot produce an invalid enum.
vibez::ui::ScreenStage::Mode StageModeFromName(const QString& name) {
    if (name == QLatin1String("fill")) return vibez::ui::ScreenStage::Mode::Fill;
    if (name == QLatin1String("actual")) return vibez::ui::ScreenStage::Mode::Actual;
    return vibez::ui::ScreenStage::Mode::Fit;
}

QString StageModeName(const vibez::ui::ScreenStage::Mode mode) {
    switch (mode) {
    case vibez::ui::ScreenStage::Mode::Fill: return QStringLiteral("fill");
    case vibez::ui::ScreenStage::Mode::Actual: return QStringLiteral("actual");
    case vibez::ui::ScreenStage::Mode::Fit: break;
    }
    return QStringLiteral("fit");
}

// Everyone sharing in the channel the local user is in. VibeZ relays video per
// channel, so a sharer somewhere else must not appear in the watch affordances.
QVector<vibez::ui::ScreenViewer::Sharer> SharingParticipants(
    const std::vector<vibez::client::UserInfo>& users, const quint32 selfId) {
    quint32 selfChannel = 0;
    for (const auto& user : users) {
        if (user.id == selfId) {
            selfChannel = user.channel;
            break;
        }
    }

    QVector<vibez::ui::ScreenViewer::Sharer> sharers;
    if (selfChannel == 0) return sharers;
    for (const auto& user : users) {
        if (user.id == selfId || !user.sharing || user.channel != selfChannel) continue;
        sharers.push_back({user.id, QString::fromStdString(user.name)});
    }
    return sharers;
}

vibez::audio::AudioProcessingSettings ToAudioProcessing(const vibez::ui::AudioSettings& audio) {
    vibez::audio::AudioProcessingSettings processing;
    processing.echoCancellation = audio.echoCancellation;
    processing.noiseSuppression = audio.noiseSuppression;
    processing.automaticGain = audio.automaticGain;
    processing.voiceActivityDetection = audio.voiceActivity;
    processing.voiceActivityThresholdDb = audio.voiceActivityThresholdDb;
    processing.noiseSuppressionLevel = audio.noiseSuppressionLevel;
    return processing;
}

} // namespace

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent), controller_(new SessionController(this)) {
    settings_ = vibez::ui::AppSettings::Load();
    vibez::ui::theme::apply(*qApp, settings_.appearance);
    shareFps_ = settings_.video.fps;
    shareJpegQuality_ = settings_.video.jpegQuality;
    shareMaxWidth_ = settings_.video.maxWidth;
    shareBitrateMbps_ = settings_.video.bitrateMbps;
    shareSystemAudio_ = settings_.audio.shareSystemAudio;
    controller_->setAudioDevices(settings_.audio.captureDeviceId, settings_.audio.playbackDeviceId);
    controller_->setMicrophoneGain(settings_.audio.microphoneGain);
    controller_->setMasterVolume(static_cast<float>(settings_.audio.masterVolume) / 100.0F);
    controller_->setAudioProcessing(ToAudioProcessing(settings_.audio));
    controller_->setVideoBitrate(static_cast<double>(settings_.video.bitrateMbps) * 1000000.0);
    controller_->setForceTcpMedia(settings_.network.forceTcpMedia);

    buildUi();

    auto* settingsShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+,")), this);
    connect(settingsShortcut, &QShortcut::activated, this, &MainWindow::openSettings);

    connect(controller_, &SessionController::connectionStateChanged, this, &MainWindow::onConnectionStateChanged);
    connect(controller_, &SessionController::sessionChanged, this, &MainWindow::onSessionChanged);
    connect(controller_, &SessionController::channelsChanged, this, &MainWindow::onChannelsChanged);
    connect(controller_, &SessionController::usersChanged, this, &MainWindow::onUsersChanged);
    connect(controller_, &SessionController::audioStateChanged, this, &MainWindow::updateAudioLabel);
    connect(controller_, &SessionController::errorRaised, this, [this](const QString& message) {
        appendLog(QStringLiteral("Servidor: ") + message);
    });
    connect(controller_, &SessionController::keyframeRequested, this, [this](const quint32 requesterId) {
        appendLog(QStringLiteral("Keyframe solicitado por #%1.").arg(requesterId));
        // The next captured frame is sent as a keyframe so the remote viewer can
        // rebuild its decoder state instead of waiting for the next periodic one.
        forceKeyframe_ = true;
    });
    connect(controller_, &SessionController::videoFrameReceived, this, &MainWindow::onVideoFrameReceived);
    connect(controller_, &SessionController::chatMessageReceived, this,
            [this](const quint32 senderId, const QString& senderName, const QString& text) {
        appendChat(senderName, senderId, text);
    });
    connect(controller_, &SessionController::typingReceived, this, &MainWindow::onTypingReceived);
    typingTimer_ = new QTimer(this);
    typingTimer_->setInterval(1000);
    connect(typingTimer_, &QTimer::timeout, this, &MainWindow::refreshTypingIndicator);
    // The watchdog only speaks up when it actually changed something, so these
    // lines do not spam the log on a healthy call.
    connect(controller_, &SessionController::audioRecovered, this, [this] {
        appendLog(QStringLiteral("Áudio recuperado automaticamente."));
        notifyIfAway(QStringLiteral("Áudio recuperado"),
                     QStringLiteral("O microfone e a saída de som voltaram."));
    });
    connect(controller_, &SessionController::audioRecoveryFailed, this, [this](const QString& message) {
        appendLog(message);
        notifyIfAway(QStringLiteral("Problema no áudio"), message);
    });
    connect(controller_, &SessionController::audioDevicesSwitched, this, [this] {
        appendLog(QStringLiteral("Dispositivo de áudio padrão mudou; o áudio foi movido para ele."));
        notifyIfAway(QStringLiteral("Dispositivo de áudio"),
                     QStringLiteral("O VibeZ passou a usar o novo dispositivo padrão do Windows."));
    });

    auto* levelTimer = new QTimer(this);
    levelTimer->setInterval(100);
    connect(levelTimer, &QTimer::timeout, this, &MainWindow::updateLevels);
    levelTimer->start();

    shareTimer_ = new QTimer(this);
    shareTimer_->setInterval(100);
    connect(shareTimer_, &QTimer::timeout, this, &MainWindow::captureScreenFrame);

    // RegisterHotKey only reports the press; this timer watches the key state to
    // detect the release and close the microphone again.
    pushToTalkTimer_ = new QTimer(this);
    pushToTalkTimer_->setInterval(40);
    connect(pushToTalkTimer_, &QTimer::timeout, this, [this] {
        if (!pushToTalkHeld_) {
            pushToTalkTimer_->stop();
            return;
        }
        if ((GetAsyncKeyState(pushToTalkVirtualKey_) & 0x8000) == 0) setPushToTalkHeld(false);
    });
    applyPushToTalkSettings();

    setWindowTitle(QStringLiteral("VibeZ"));
    setWindowIcon(QIcon(vibez::ui::icons::appIcon(256)));
    setupTray();
    registerGlobalHotkeys();
    setupUpdates();
    resize(1120, 720);
    if (!settings_.windowGeometry.isEmpty()) restoreGeometry(settings_.windowGeometry);
    setStageMode(StageModeFromName(settings_.stage.mode), false);
    showConnectPage();
    updateAudioLabel();
    updateStatusBar();
    startVideoDecodeWorker();
}

MainWindow::~MainWindow() {
    // Also stops the WGC capture callback before the window starts tearing down.
    releaseCapture();
    stopVideoDecodeWorker();
    // Stop the worker threads and drop the UI connections before QObject
    // destroys the child controller, which emits state signals while stopping.
    disconnect(controller_, nullptr, this, nullptr);
    controller_->stop();
}

void MainWindow::buildUi() {
    pages_ = new QStackedWidget(this);
    connectPage_ = buildConnectPage();
    roomPage_ = buildRoomPage();
    pages_->addWidget(connectPage_);
    pages_->addWidget(roomPage_);
    setCentralWidget(pages_);
}

QWidget* MainWindow::buildConnectPage() {
    auto* page = new QWidget;
    page->setObjectName(QStringLiteral("rail"));
    auto* outer = new QVBoxLayout(page);
    outer->setContentsMargins(24, 24, 24, 24);
    outer->addStretch(1);

    auto* card = new QWidget;
    card->setObjectName(QStringLiteral("card"));
    card->setFixedWidth(460);
    auto* layout = new QVBoxLayout(card);
    layout->setContentsMargins(32, 32, 32, 28);
    layout->setSpacing(16);

    auto* logoRow = new QHBoxLayout;
    auto* logo = new QLabel;
    logo->setPixmap(vibez::ui::icons::avatar(QStringLiteral("VibeZ"), 56));
    logo->setFixedSize(56, 56);
    auto* titleColumn = new QVBoxLayout;
    titleColumn->setSpacing(0);
    auto* title = new QLabel(QStringLiteral("Bem-vindo ao VibeZ"));
    title->setObjectName(QStringLiteral("appTitle"));
    auto* subtitle = new QLabel(QStringLiteral("Voz e tela para o seu grupo, sem complicação."));
    subtitle->setObjectName(QStringLiteral("appSubtitle"));
    titleColumn->addWidget(title);
    titleColumn->addWidget(subtitle);
    logoRow->addWidget(logo, 0, Qt::AlignTop);
    logoRow->addSpacing(14);
    logoRow->addLayout(titleColumn, 1);
    layout->addLayout(logoRow);
    layout->addSpacing(4);

    auto* nicknameLabel = SectionLabel(QStringLiteral("COMO QUER SER CHAMADO"));
    nicknameEdit_ = new QLineEdit;
    nicknameEdit_->setMaxLength(32);
    nicknameEdit_->setPlaceholderText(QStringLiteral("Seu apelido"));
    nicknameEdit_->setText(settings_.identity.nickname);
    layout->addWidget(nicknameLabel);
    layout->addWidget(nicknameEdit_);

    auto* serverLabel = SectionLabel(QStringLiteral("SERVIDOR"));
    auto* serverRow = new QHBoxLayout;
    serverRow->setSpacing(8);
    hostEdit_ = new QLineEdit;
    hostEdit_->setPlaceholderText(QStringLiteral("Endereço IPv4"));
    hostEdit_->setText(settings_.identity.host);
    portSpin_ = new QSpinBox;
    portSpin_->setRange(1, 65535);
    portSpin_->setValue(settings_.identity.port);
    portSpin_->setFixedWidth(96);
    serverRow->addWidget(hostEdit_, 1);
    serverRow->addWidget(portSpin_, 0);
    layout->addWidget(serverLabel);
    layout->addLayout(serverRow);

    connectButton_ = new QPushButton(QStringLiteral("Conectar"));
    connectButton_->setObjectName(QStringLiteral("primaryButton"));
    connectButton_->setDefault(true);
    connectButton_->setCursor(Qt::PointingHandCursor);
    auto* settingsButton = new QPushButton(QStringLiteral("Configurações de áudio"));
    settingsButton->setObjectName(QStringLiteral("ghostButton"));
    settingsButton->setToolTip(
        QStringLiteral("Escolher microfone, alto-falante, apelido e qualidade do vídeo (Ctrl+,)."));
    connect(settingsButton, &QPushButton::clicked, this, &MainWindow::openSettings);
    auto* buttonRow = new QHBoxLayout;
    buttonRow->addWidget(settingsButton, 0);
    buttonRow->addStretch(1);
    buttonRow->addWidget(connectButton_, 0);
    layout->addSpacing(4);
    layout->addLayout(buttonRow);

    connectStatus_ = new QLabel(QStringLiteral("Informe o servidor para entrar."));
    connectStatus_->setObjectName(QStringLiteral("hint"));
    connectStatus_->setWordWrap(true);
    layout->addWidget(connectStatus_);

    connectAudio_ = new QLabel;
    connectAudio_->setObjectName(QStringLiteral("hint"));
    connectAudio_->setWordWrap(true);
    layout->addWidget(connectAudio_);

    // Version and manual update entry point. The button text changes with the
    // update state (check, download, restart) but stays on this page so the
    // feature is discoverable without opening the settings dialog.
    auto* updateRow = new QHBoxLayout;
    updateRow->setSpacing(8);
    versionLabel_ = new QLabel(QStringLiteral("Versão %1").arg(QStringLiteral(VIBEZ_VERSION_STRING)));
    versionLabel_->setObjectName(QStringLiteral("hint"));
    updateButton_ = new QPushButton(QStringLiteral("Verificar atualizações"));
    updateButton_->setObjectName(QStringLiteral("ghostButton"));
    updateButton_->setCursor(Qt::PointingHandCursor);
    updateRow->addWidget(versionLabel_, 0);
    updateRow->addStretch(1);
    updateRow->addWidget(updateButton_, 0);
    layout->addLayout(updateRow);

    auto* note = new QLabel(QStringLiteral("Sem autenticação ou TLS nesta versão. Em Configurações você escolhe o "
                                           "microfone, o alto-falante e o atalho de push-to-talk."));
    note->setObjectName(QStringLiteral("hint"));
    note->setWordWrap(true);
    layout->addWidget(note);

    outer->addWidget(card, 0, Qt::AlignHCenter);
    outer->addStretch(1);

    connect(connectButton_, &QPushButton::clicked, this, &MainWindow::connectToServer);
    connect(nicknameEdit_, &QLineEdit::returnPressed, this, &MainWindow::connectToServer);
    connect(hostEdit_, &QLineEdit::returnPressed, this, &MainWindow::connectToServer);
    connect(updateButton_, &QPushButton::clicked, this, &MainWindow::handleUpdateButton);
    return page;
}

QWidget* MainWindow::buildRoomPage() {
    auto* page = new QWidget;
    page->setObjectName(QStringLiteral("shell"));
    page->setAttribute(Qt::WA_StyledBackground, true);

    auto* layout = new QHBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(buildRail());
    layout->addWidget(buildSidebar());
    layout->addWidget(buildContent(), 1);
    layout->addWidget(buildMemberPanel());

    connect(micButton_, &QPushButton::toggled, this, &MainWindow::toggleMicrophone);
    connect(deafenButton_, &QPushButton::toggled, this, &MainWindow::toggleDeafen);
    connect(shareButton_, &QPushButton::toggled, this, &MainWindow::toggleSharing);
    connect(restartAudioButton_, &QPushButton::clicked, this, &MainWindow::restartAudio);
    connect(settingsButton_, &QPushButton::clicked, this, &MainWindow::openSettings);
    connect(disconnectButton_, &QPushButton::clicked, this, &MainWindow::disconnectFromServer);

    connect(channelList_, &QListWidget::itemClicked, this, [this](QListWidgetItem*) { onJoinSelectedChannel(); });
    connect(newChannelButton_, &QPushButton::clicked, this, &MainWindow::onCreateChannel);
    connect(newChannelEdit_, &QLineEdit::returnPressed, this, &MainWindow::onCreateChannel);
    connect(chatInput_, &vibez::ui::ChatInput::submitted, this, &MainWindow::sendChat);

    // MemberList owns the per-user controls; MainWindow only keeps the session
    // state in sync so a rebuilt list still shows the chosen values.
    connect(memberList_, &MemberList::voiceVolumeChanged, this, [this](const quint32 id, const int percent) {
        userVolumes_.insert(id, percent);
        controller_->setUserVolume(id, static_cast<float>(percent) / 100.0F);
        rememberUserAudio(id);
    });
    connect(memberList_, &MemberList::screenVolumeChanged, this, [this](const quint32 id, const int percent) {
        userScreenVolumes_.insert(id, percent);
        controller_->setUserScreenVolume(id, static_cast<float>(percent) / 100.0F);
        rememberUserAudio(id);
    });
    connect(memberList_, &MemberList::mutedForMeToggled, this, [this](const quint32 id, const bool muted) {
        if (muted) userPlaybackMuted_.insert(id);
        else userPlaybackMuted_.remove(id);
        controller_->setUserMuted(id, muted);
        // A mute is a deliberate, discrete action: persist it right away so it
        // survives even if the client is killed instead of closed.
        rememberUserAudio(id);
        settings_.Save();
        refreshMemberList();
    });
    connect(memberList_, &MemberList::keyframeRequested, this, [this](const quint32 id) {
        if (id == 0 || id == controller_->sessionId()) {
            appendLog(QStringLiteral("Selecione outro participante para pedir um keyframe."));
            return;
        }
        if (!controller_->requestKeyframe(id)) appendLog(QStringLiteral("Não foi possível pedir o keyframe."));
        else appendLog(QStringLiteral("Keyframe solicitado a #%1.").arg(id));
    });
    connect(memberList_, &MemberList::watchRequested, this, &MainWindow::openStreamViewer);

    return page;
}

QWidget* MainWindow::buildRail() {
    auto* rail = new QWidget;
    rail->setObjectName(QStringLiteral("rail"));
    rail->setAttribute(Qt::WA_StyledBackground, true);
    rail->setFixedWidth(72);

    auto* layout = new QVBoxLayout(rail);
    layout->setContentsMargins(0, 12, 0, 12);
    layout->setSpacing(8);

    railServerButton_ = new QPushButton(QStringLiteral("V"));
    railServerButton_->setObjectName(QStringLiteral("railButton"));
    railServerButton_->setFixedSize(48, 48);
    railServerButton_->setToolTip(QStringLiteral("Servidor conectado"));
    railServerButton_->setCursor(Qt::PointingHandCursor);
    layout->addWidget(railServerButton_, 0, Qt::AlignHCenter);

    auto* separator = new QFrame;
    separator->setObjectName(QStringLiteral("railSeparator"));
    separator->setFixedSize(32, 1);
    layout->addWidget(separator, 0, Qt::AlignHCenter);

    railAddButton_ = new QPushButton(QStringLiteral("+"));
    railAddButton_->setObjectName(QStringLiteral("railAddButton"));
    railAddButton_->setFixedSize(48, 48);
    railAddButton_->setToolTip(QStringLiteral("Criar um canal"));
    railAddButton_->setCursor(Qt::PointingHandCursor);
    layout->addWidget(railAddButton_, 0, Qt::AlignHCenter);
    connect(railAddButton_, &QPushButton::clicked, this, [this] {
        newChannelRow_->setVisible(!newChannelRow_->isVisible());
        if (newChannelRow_->isVisible()) newChannelEdit_->setFocus();
    });

    layout->addStretch(1);

    // A subtle badge mirrors Discord's server icon: the number of participants
    // in the room, since VibeZ only joins one server at a time.
    railBadge_ = new QLabel;
    railBadge_->setObjectName(QStringLiteral("badge"));
    railBadge_->setAttribute(Qt::WA_StyledBackground, true);
    railBadge_->setAlignment(Qt::AlignCenter);
    railBadge_->setFixedSize(20, 20);
    railBadge_->setVisible(false);
    layout->addWidget(railBadge_, 0, Qt::AlignHCenter);

    return rail;
}

QWidget* MainWindow::buildSidebar() {
    auto* sidebar = new QWidget;
    sidebar->setObjectName(QStringLiteral("sidebar"));
    sidebar->setAttribute(Qt::WA_StyledBackground, true);
    sidebar->setFixedWidth(248);

    auto* layout = new QVBoxLayout(sidebar);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* serverBar = new QWidget;
    serverBar->setObjectName(QStringLiteral("headerBar"));
    serverBar->setAttribute(Qt::WA_StyledBackground, true);
    serverBar->setFixedHeight(48);
    auto* serverLayout = new QHBoxLayout(serverBar);
    serverLayout->setContentsMargins(16, 0, 8, 0);
    serverLayout->setSpacing(4);
    serverName_ = new QLabel(QStringLiteral("VibeZ"));
    serverName_->setObjectName(QStringLiteral("serverName"));
    serverMenuButton_ = IconButton("Opções do servidor", vibez::ui::icons::Glyph::ChevronDown);
    serverMenuButton_->setFixedSize(24, 24);
    serverMenuButton_->setIconSize(QSize(16, 16));
    connect(serverMenuButton_, &QPushButton::clicked, this, [this] {
        QMenu menu(this);
        auto* settings = menu.addAction(QStringLiteral("Configurações do usuário"));
        auto* network = menu.addAction(QStringLiteral("Estatísticas de rede"));
        auto* disconnect = menu.addAction(QStringLiteral("Desconectar"));
        const QAction* chosen = menu.exec(serverMenuButton_->mapToGlobal(QPoint(0, serverMenuButton_->height())));
        if (chosen == settings) openSettings();
        else if (chosen == network) showNetworkStats();
        else if (chosen == disconnect) disconnectFromServer();
    });
    serverLayout->addWidget(serverName_, 1);
    serverLayout->addWidget(serverMenuButton_);
    layout->addWidget(serverBar);

    auto* channelHeader = new QWidget;
    auto* channelHeaderLayout = new QHBoxLayout(channelHeader);
    channelHeaderLayout->setContentsMargins(16, 14, 8, 4);
    channelHeaderLayout->setSpacing(4);
    channelHeaderLayout->addWidget(SectionLabel(QStringLiteral("CANAIS DE VOZ")), 1);
    auto* addChannel = IconButton("Criar canal", vibez::ui::icons::Glyph::Plus);
    addChannel->setFixedSize(20, 20);
    addChannel->setIconSize(QSize(14, 14));
    connect(addChannel, &QPushButton::clicked, this, [this] {
        newChannelRow_->setVisible(!newChannelRow_->isVisible());
        if (newChannelRow_->isVisible()) newChannelEdit_->setFocus();
    });
    channelHeaderLayout->addWidget(addChannel);
    layout->addWidget(channelHeader);

    channelList_ = new QListWidget;
    channelList_->setObjectName(QStringLiteral("channelList"));
    channelList_->setFrameShape(QFrame::NoFrame);
    channelList_->setFocusPolicy(Qt::NoFocus);
    channelList_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    channelList_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    channelList_->setToolTip(QStringLiteral("Clique em um canal para entrar."));
    layout->addWidget(channelList_, 1);

    newChannelRow_ = new QWidget;
    auto* createRow = new QHBoxLayout(newChannelRow_);
    createRow->setContentsMargins(12, 4, 12, 4);
    createRow->setSpacing(4);
    newChannelEdit_ = new QLineEdit;
    newChannelEdit_->setPlaceholderText(QStringLiteral("Novo canal"));
    newChannelEdit_->setMaxLength(64);
    newChannelButton_ = IconButton("Criar canal", vibez::ui::icons::Glyph::Plus);
    connect(newChannelButton_, &QPushButton::clicked, this, &MainWindow::onCreateChannel);
    connect(newChannelEdit_, &QLineEdit::returnPressed, this, &MainWindow::onCreateChannel);
    createRow->addWidget(newChannelEdit_, 1);
    createRow->addWidget(newChannelButton_);
    newChannelRow_->setVisible(false);
    layout->addWidget(newChannelRow_);

    layout->addWidget(buildVoicePanel());
    layout->addWidget(buildUserPanel());

    return sidebar;
}

QWidget* MainWindow::buildVoicePanel() {
    auto* panel = new QWidget;
    panel->setObjectName(QStringLiteral("voicePanel"));
    panel->setAttribute(Qt::WA_StyledBackground, true);
    auto* layout = new QVBoxLayout(panel);
    layout->setContentsMargins(12, 8, 12, 8);
    layout->setSpacing(4);

    auto* titleRow = new QHBoxLayout;
    titleRow->setSpacing(6);
    currentChannel_ = new QLabel(QStringLiteral("Sem canal"));
    currentChannel_->setObjectName(QStringLiteral("userName"));
    shareButton_ = IconButton("Compartilhar a tela com o canal", vibez::ui::icons::Glyph::Monitor);
    shareButton_->setCheckable(true);
    shareButton_->setFixedSize(26, 26);
    shareButton_->setIconSize(QSize(16, 16));
    titleRow->addWidget(currentChannel_, 1);
    titleRow->addWidget(shareButton_);
    layout->addLayout(titleRow);

    voiceStatus_ = new QLabel(QStringLiteral("Não conectado à voz"));
    voiceStatus_->setObjectName(QStringLiteral("memberStatus"));
    layout->addWidget(voiceStatus_);

    audioLabel_ = new QLabel;
    audioLabel_->setObjectName(QStringLiteral("hint"));
    audioLabel_->setWordWrap(true);
    layout->addWidget(audioLabel_);

    auto* levelRow = new QHBoxLayout;
    levelRow->setSpacing(8);
    auto* levelIcon = new QLabel;
    levelIcon->setPixmap(vibez::ui::icons::pixmap(vibez::ui::icons::Glyph::Speaker,
                                                  QColor(vibez::ui::theme::kMutedDim), 14));
    localLevel_ = new QProgressBar;
    localLevel_->setRange(0, 100);
    localLevel_->setValue(0);
    localLevel_->setTextVisible(false);
    localLevel_->setFixedHeight(6);
    localLevel_->setToolTip(QStringLiteral("Nível do seu microfone"));
    levelRow->addWidget(levelIcon);
    levelRow->addWidget(localLevel_, 1);
    layout->addLayout(levelRow);

    return panel;
}

QWidget* MainWindow::buildUserPanel() {
    auto* panel = new QWidget;
    panel->setObjectName(QStringLiteral("userPanel"));
    panel->setAttribute(Qt::WA_StyledBackground, true);
    auto* layout = new QHBoxLayout(panel);
    layout->setContentsMargins(8, 6, 8, 6);
    layout->setSpacing(5);

    userAvatar_ = new QLabel;
    userAvatar_->setFixedSize(32, 32);
    userAvatar_->setPixmap(vibez::ui::icons::avatar(settings_.identity.nickname, 32));

    auto* textColumn = new QVBoxLayout;
    textColumn->setContentsMargins(0, 0, 0, 0);
    textColumn->setSpacing(0);
    userName_ = new QLabel(settings_.identity.nickname.isEmpty() ? QStringLiteral("Convidado")
                                                                : settings_.identity.nickname);
    userName_->setObjectName(QStringLiteral("userName"));
    userTag_ = new QLabel(QStringLiteral("Desconectado"));
    userTag_->setObjectName(QStringLiteral("userTag"));
    textColumn->addWidget(userName_);
    textColumn->addWidget(userTag_);
    layout->addWidget(userAvatar_);
    layout->addLayout(textColumn, 1);

    micButton_ = IconButton("Silenciar microfone", vibez::ui::icons::Glyph::Mic,
                            QColor(vibez::ui::theme::kGreen));
    micButton_->setCheckable(true);
    micButton_->setChecked(true);
    micButton_->setFixedSize(26, 26);
    micButton_->setIconSize(QSize(16, 16));

    deafenButton_ = IconButton("Ensurdecer (Ctrl+Shift+D)", vibez::ui::icons::Glyph::Headphones,
                               QColor(vibez::ui::theme::kMuted));
    deafenButton_->setCheckable(true);
    deafenButton_->setFixedSize(26, 26);
    deafenButton_->setIconSize(QSize(16, 16));

    settingsButton_ = IconButton("Configurações (Ctrl+,)", vibez::ui::icons::Glyph::Gear);
    settingsButton_->setFixedSize(26, 26);
    settingsButton_->setIconSize(QSize(16, 16));

    disconnectButton_ = IconButton("Desconectar", vibez::ui::icons::Glyph::Hangup,
                                   QColor(vibez::ui::theme::kRed));
    disconnectButton_->setFixedSize(26, 26);
    disconnectButton_->setIconSize(QSize(16, 16));

    layout->addWidget(micButton_);
    layout->addWidget(deafenButton_);
    layout->addWidget(settingsButton_);
    layout->addWidget(disconnectButton_);

    return panel;
}

QWidget* MainWindow::buildContent() {
    auto* content = new QWidget;
    content->setObjectName(QStringLiteral("content"));
    content->setAttribute(Qt::WA_StyledBackground, true);
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* header = new QWidget;
    header->setObjectName(QStringLiteral("headerBar"));
    header->setAttribute(Qt::WA_StyledBackground, true);
    header->setFixedHeight(48);
    auto* headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(16, 0, 12, 0);
    headerLayout->setSpacing(8);

    auto* hash = new QLabel;
    hash->setPixmap(vibez::ui::icons::pixmap(vibez::ui::icons::Glyph::Hash,
                                             QColor(vibez::ui::theme::kMutedDim), 20));
    headerChannel_ = new QLabel(QStringLiteral("Nenhum canal"));
    headerChannel_->setObjectName(QStringLiteral("channelTitle"));
    statusPill_ = new QLabel(QStringLiteral("Desconectado"));
    statusPill_->setObjectName(QStringLiteral("statusPill"));
    headerLayout->addWidget(hash);
    headerLayout->addWidget(headerChannel_);
    headerLayout->addWidget(statusPill_);
    headerLayout->addStretch(1);

    restartAudioButton_ = IconButton("Reiniciar áudio", vibez::ui::icons::Glyph::Restart);
    headerLayout->addWidget(VerticalSeparator());
    headerLayout->addWidget(restartAudioButton_);
    layout->addWidget(header);

    // Reconnect banner: a full-width strip above the stage so a dropped
    // connection is impossible to miss without hiding the call behind a modal.
    reconnectBanner_ = new QLabel;
    reconnectBanner_->setObjectName(QStringLiteral("reconnectBanner"));
    reconnectBanner_->setAttribute(Qt::WA_StyledBackground, true);
    reconnectBanner_->setAlignment(Qt::AlignCenter);
    reconnectBanner_->setFixedHeight(30);
    reconnectBanner_->setVisible(false);
    layout->addWidget(reconnectBanner_);

    // Banner shown above the chat while someone in the channel is sharing and
    // no viewer is open. Clicking a participant card does the same thing; the
    // banner makes a new stream discoverable without a permanent stage.
    shareBanner_ = new QWidget;
    shareBanner_->setObjectName(QStringLiteral("shareBanner"));
    shareBanner_->setAttribute(Qt::WA_StyledBackground, true);
    auto* shareBannerLayout = new QHBoxLayout(shareBanner_);
    shareBannerLayout->setContentsMargins(16, 8, 16, 8);
    shareBannerLayout->setSpacing(10);
    auto* broadcastIcon = new QLabel;
    broadcastIcon->setPixmap(vibez::ui::icons::pixmap(vibez::ui::icons::Glyph::Broadcast,
                                                      QColor(vibez::ui::theme::kGreen), 16));
    shareBannerLabel_ = new QLabel;
    shareBannerLabel_->setObjectName(QStringLiteral("hint"));
    shareBannerCombo_ = new QComboBox;
    shareBannerCombo_->setObjectName(QStringLiteral("sharerCombo"));
    shareBannerCombo_->setMinimumWidth(160);
    shareBannerCombo_->setToolTip(QStringLiteral("Escolher quem está compartilhando"));
    shareBannerCombo_->setVisible(false);
    shareBannerButton_ = new QPushButton(QStringLiteral("Assistir"));
    shareBannerButton_->setObjectName(QStringLiteral("primaryButton"));
    shareBannerButton_->setCursor(Qt::PointingHandCursor);
    shareBannerButton_->setToolTip(QStringLiteral("Abrir a transmissão escolhida"));
    shareBannerLayout->addWidget(broadcastIcon);
    shareBannerLayout->addWidget(shareBannerLabel_, 1);
    shareBannerLayout->addWidget(shareBannerCombo_);
    shareBannerLayout->addWidget(shareBannerButton_);
    shareBanner_->setVisible(false);
    connect(shareBannerButton_, &QPushButton::clicked, this, [this] {
        if (!shareBannerCombo_) return;
        const quint32 id = shareBannerCombo_->currentData().toUInt();
        if (id != 0) openStreamViewer(id);
    });
    layout->addWidget(shareBanner_);

    // F11 mirrors the viewer button and works while the viewer or the room has
    // focus. With no viewer open it simply explains that there is nothing to
    // expand.
    auto* fullScreenShortcut = new QShortcut(QKeySequence(Qt::Key_F11), this);
    connect(fullScreenShortcut, &QShortcut::activated, this, &MainWindow::toggleStageFullScreen);

    auto* chatPanel = new QWidget;
    chatPanel->setObjectName(QStringLiteral("chatPanel"));
    chatPanel->setAttribute(Qt::WA_StyledBackground, true);
    auto* chatLayout = new QVBoxLayout(chatPanel);
    chatLayout->setContentsMargins(0, 0, 0, 0);
    chatLayout->setSpacing(0);

    auto* tabs = new QWidget;
    auto* tabsLayout = new QHBoxLayout(tabs);
    tabsLayout->setContentsMargins(16, 8, 16, 0);
    tabsLayout->setSpacing(4);
    chatTabButton_ = new QPushButton(QStringLiteral("Chat"));
    chatTabButton_->setObjectName(QStringLiteral("ghostButton"));
    chatTabButton_->setCheckable(true);
    chatTabButton_->setChecked(true);
    chatTabButton_->setCursor(Qt::PointingHandCursor);
    logTabButton_ = new QPushButton(QStringLiteral("Registro"));
    logTabButton_->setObjectName(QStringLiteral("ghostButton"));
    logTabButton_->setCheckable(true);
    logTabButton_->setCursor(Qt::PointingHandCursor);
    connect(chatTabButton_, &QPushButton::clicked, this, [this] { setChatMode(false); });
    connect(logTabButton_, &QPushButton::clicked, this, [this] { setChatMode(true); });
    tabsLayout->addWidget(chatTabButton_);
    tabsLayout->addWidget(logTabButton_);
    tabsLayout->addStretch(1);
    chatLayout->addWidget(tabs);

    chatView_ = new QPlainTextEdit;
    chatView_->setObjectName(QStringLiteral("chatView"));
    chatView_->setReadOnly(true);
    chatView_->setMaximumBlockCount(500);
    chatView_->setPlaceholderText(QStringLiteral("As mensagens deste canal aparecem aqui."));
    chatView_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(chatView_, &QWidget::customContextMenuRequested, this, [this](const QPoint& position) {
        QMenu menu(chatView_);
        auto* clear = menu.addAction(QStringLiteral("Limpar conversa deste canal"));
        clear->setEnabled(chatHistoryChannel_ != 0 && !chatEntries_.isEmpty());
        connect(clear, &QAction::triggered, this, [this] {
            if (chatHistoryChannel_ == 0) return;
            chatStore_.clear(chatServerKey(), chatHistoryChannel_);
            chatEntries_.clear();
            chatView_->clear();
            appendLog(QStringLiteral("Histórico local deste canal apagado."));
        });
        menu.exec(chatView_->mapToGlobal(position));
    });
    logView_ = new QPlainTextEdit;
    logView_->setObjectName(QStringLiteral("logView"));
    logView_->setReadOnly(true);
    logView_->setMaximumBlockCount(500);
    chatStack_ = new QStackedWidget;
    chatStack_->addWidget(chatView_);
    chatStack_->addWidget(logView_);
    auto* padding = new QWidget;
    auto* paddingLayout = new QVBoxLayout(padding);
    paddingLayout->setContentsMargins(16, 4, 8, 4);
    paddingLayout->addWidget(chatStack_);
    chatLayout->addWidget(padding, 1);

    typingStatus_ = new QLabel;
    typingStatus_->setObjectName(QStringLiteral("typingIndicator"));
    typingStatus_->setVisible(false);
    chatLayout->addWidget(typingStatus_);

    auto* composer = new QWidget;
    composer->setObjectName(QStringLiteral("composer"));
    composer->setAttribute(Qt::WA_StyledBackground, true);
    auto* composerLayout = new QHBoxLayout(composer);
    composerLayout->setContentsMargins(16, 4, 16, 12);
    composerLayout->setSpacing(8);
    chatInput_ = new vibez::ui::ChatInput;
    chatInput_->setPlaceholderText(QStringLiteral("Conversar em #canal"));
    chatInput_->setToolTip(QStringLiteral("Enter envia • Shift+Enter quebra a linha"));
    // One tick every two seconds is enough for the other side to see "digitando"
    // continuously without flooding the control channel.
    connect(chatInput_, &QPlainTextEdit::textChanged, this, [this] {
        if (!controller_->isRunning()) return;
        if (chatInput_->toPlainText().trimmed().isEmpty()) return;
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        if (now - lastTypingSentMs_ < 2000) return;
        lastTypingSentMs_ = now;
        controller_->sendTyping();
    });
    auto* sendButton = new QPushButton;
    sendButton->setObjectName(QStringLiteral("primaryButton"));
    sendButton->setIcon(vibez::ui::icons::icon(vibez::ui::icons::Glyph::Send, QColor(QStringLiteral("#ffffff")), 16));
    sendButton->setIconSize(QSize(16, 16));
    sendButton->setFixedSize(38, 38);
    sendButton->setToolTip(QStringLiteral("Enviar mensagem"));
    sendButton->setCursor(Qt::PointingHandCursor);
    connect(sendButton, &QPushButton::clicked, this, &MainWindow::sendChat);
    composerLayout->addWidget(chatInput_, 1);
    composerLayout->addWidget(sendButton);
    chatLayout->addWidget(composer);

    layout->addWidget(chatPanel, 1);

    return content;
}

QWidget* MainWindow::buildMemberPanel() {
    auto* panel = new QWidget;
    panel->setObjectName(QStringLiteral("panels"));
    panel->setAttribute(Qt::WA_StyledBackground, true);
    panel->setFixedWidth(240);
    auto* layout = new QVBoxLayout(panel);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* header = new QWidget;
    header->setObjectName(QStringLiteral("headerBar"));
    header->setAttribute(Qt::WA_StyledBackground, true);
    header->setFixedHeight(48);
    auto* headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(16, 0, 16, 0);
    headerLayout->setSpacing(6);
    auto* icon = new QLabel;
    icon->setPixmap(vibez::ui::icons::pixmap(vibez::ui::icons::Glyph::Users,
                                             QColor(vibez::ui::theme::kMutedDim), 16));
    memberCount_ = new QLabel(QStringLiteral("0"));
    memberCount_->setObjectName(QStringLiteral("memberStatus"));
    headerLayout->addWidget(icon);
    headerLayout->addWidget(SectionLabel(QStringLiteral("PARTICIPANTES")), 1);
    headerLayout->addWidget(memberCount_);
    layout->addWidget(header);

    memberList_ = new MemberList;
    layout->addWidget(memberList_, 1);

    return panel;
}

void MainWindow::setConnectionFields(const QString& host, const quint16 port, const QString& nickname) {
    hostEdit_->setText(host);
    portSpin_->setValue(port);
    nicknameEdit_->setText(nickname);
}

void MainWindow::setAutoJoinChannel(const quint32 channelId) { autoJoinChannel_ = channelId; }

void MainWindow::connectToServer() {
    const QString host = hostEdit_->text().trimmed();
    const QString nickname = nicknameEdit_->text().trimmed();
    if (host.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("VibeZ"), QStringLiteral("Informe o endereço do servidor."));
        return;
    }
    if (nickname.isEmpty() || nickname.toUtf8().size() > 32) {
        QMessageBox::warning(this, QStringLiteral("VibeZ"), QStringLiteral("O apelido deve ter de 1 a 32 bytes."));
        return;
    }

    QString error;
    if (!controller_->start(host, static_cast<quint16>(portSpin_->value()), nickname, error)) {
        QMessageBox::critical(this, QStringLiteral("VibeZ"), QStringLiteral("Não foi possível iniciar a sessão: ") + error);
        return;
    }

    // Every server has its own local chat log, keyed by host:port.
    serverKey_ = QStringLiteral("%1:%2").arg(host, QString::number(portSpin_->value()));
    chatHistoryChannel_ = 0;
    chatEntries_.clear();
    unreadChat_ = 0;
    updateChatBadge();
    if (chatView_) chatView_->clear();

    appendLog(QStringLiteral("Conectando a %1:%2 como %3…").arg(host).arg(portSpin_->value()).arg(nickname));
    if (!controller_->audioRunning()) {
        appendLog(QStringLiteral("Áudio indisponível: ") + controller_->audioError());
    } else if (!controller_->microphoneRunning()) {
        appendLog(QStringLiteral("Você está ouvindo o canal, mas o microfone não abriu: ") +
                  controller_->microphoneError());
    }
    if (pushToTalkEnabled_) controller_->setLocalMuted(true);
    qInfo("VibeZ: audio %s", controller_->audioRunning() ? "ativo" : "indisponivel");

    connectButton_->setEnabled(false);
    connectButton_->setText(QStringLiteral("Conectando…"));
    connectStatus_->setText(QStringLiteral("Conectando a %1:%2…").arg(host).arg(portSpin_->value()));
    updateAudioLabel();
    updateStatusBar();
}

void MainWindow::disconnectFromServer() {
    const bool wasRunning = controller_->isRunning();
    inRoom_ = false;
    controller_->stop();
    clearRoom();
    appendLog(wasRunning ? QStringLiteral("Sessão encerrada.") : QStringLiteral("Sessão não estava ativa."));
    showConnectPage();
    updateStatusBar();
}

void MainWindow::onConnectionStateChanged() {
    const ConnectionState state = controller_->state();
    qInfo("VibeZ: estado da conexao: %s", StateTextUtf8(state));

    switch (state) {
    case ConnectionState::Disconnected:
        connectStatus_->setText(QStringLiteral("Desconectado."));
        if (reconnectBanner_) reconnectBanner_->setVisible(false);
        if (restartAudioButton_) restartAudioButton_->setEnabled(false);
        if (inRoom_) {
            notifyIfAway(QStringLiteral("Desconectado"),
                         QStringLiteral("A conexão com o servidor foi encerrada."));
        }
        if (inRoom_ && controller_->isRunning()) {
            appendLog(QStringLiteral("Desconectado do servidor."));
            disconnectFromServer();
        }
        break;
    case ConnectionState::Connecting:
        connectStatus_->setText(QStringLiteral("Conectando…"));
        if (reconnectBanner_) reconnectBanner_->setVisible(false);
        break;
    case ConnectionState::Connected:
        connectStatus_->setText(QStringLiteral("Conectado."));
        reconnectNotified_ = false;
        if (reconnectBanner_) reconnectBanner_->setVisible(false);
        if (restartAudioButton_) restartAudioButton_->setEnabled(true);
        if (!inRoom_) {
            showRoomPage();
            appendLog(QStringLiteral("Conectado ao servidor."));
        }
        break;
    case ConnectionState::Reconnecting: {
        const quint32 attempt = controller_->reconnectAttempt();
        connectStatus_->setText(QStringLiteral("Conexão perdida; reconectando…"));
        if (reconnectBanner_) {
            reconnectBanner_->setText(
                attempt > 1 ? QStringLiteral("Sem conexão com o servidor — nova tentativa em instantes… (tentativa %1)")
                                  .arg(attempt)
                            : QStringLiteral("Sem conexão com o servidor — reconectando…"));
            reconnectBanner_->setVisible(true);
        }
        if (inRoom_) appendLog(QStringLiteral("Conexão perdida; tentando reconectar…"));
        if (!reconnectNotified_) {
            reconnectNotified_ = true;
            notifyIfAway(QStringLiteral("Conexão perdida"), QStringLiteral("Tentando reconectar…"));
        }
        break;
    }
    }
    syncTray();
    updateStatusBar();
}

void MainWindow::onSessionChanged() {
    if (controller_->sessionId() != 0 && muted_) {
        // The tray can mute before a session exists; publish that intent as soon
        // as the server assigns an id so the UI and the server agree.
        controller_->setMuted(true);
    }
    if (controller_->sessionId() != 0 && autoJoinChannel_ != 0) {
        const quint32 channelId = autoJoinChannel_;
        autoJoinChannel_ = 0;
        if (controller_->joinChannel(channelId)) {
            currentChannelId_ = channelId;
            appendLog(QStringLiteral("Entrando no canal %1…").arg(channelName(channelId)));
        }
    }
    if (controller_->sessionId() != 0) {
        if (sessionSeen_) resyncAfterReconnect();
        else sessionSeen_ = true;
    }
    updateStatusBar();
}

// Called on every HelloAccepted, including the one that follows a dropped
// connection. The server assigns a new session id and keeps no channel or
// sharing state, so the client republishes what the user had chosen.
void MainWindow::resyncAfterReconnect() {
    if (muted_) controller_->setMuted(true);

    if (sharing_ && shareWidth_ > 0 && shareHeight_ > 0) {
        QString ignored;
        if (shareSystemAudio_) controller_->setSystemAudioEnabled(true, ignored);
        if (controller_->setSharing(true, shareWidth_, shareHeight_)) {
            forceKeyframe_ = true;
            appendLog(QStringLiteral("Compartilhamento retomado após reconectar."));
        } else {
            appendLog(QStringLiteral("Não foi possível retomar o compartilhamento após reconectar."));
        }
    }

    if (currentChannelId_ != 0) {
        const quint32 selfId = controller_->sessionId();
        bool alreadyThere = false;
        for (const auto& user : controller_->users()) {
            if (user.id == selfId) {
                alreadyThere = user.channel == currentChannelId_;
                break;
            }
        }
        if (!alreadyThere && controller_->joinChannel(currentChannelId_)) {
            appendLog(QStringLiteral("Reentrando no canal %1…").arg(channelName(currentChannelId_)));
        }
    }
}

void MainWindow::onChannelsChanged() {
    const quint32 selected = channelList_->currentItem() ? channelList_->currentItem()->data(Qt::UserRole).toUInt() : 0U;
    const QSignalBlocker blocker(channelList_);
    channelList_->clear();
    for (const auto& channel : controller_->channels()) {
        auto* item = new QListWidgetItem(QString::fromStdString(channel.name));
        item->setData(Qt::UserRole, channel.id);
        item->setToolTip(QStringLiteral("Canal #%1 • clique para entrar").arg(channel.id));
        item->setIcon(vibez::ui::icons::icon(vibez::ui::icons::Glyph::Hash,
                                            QColor(vibez::ui::theme::kMutedDim), 16));
        item->setSizeHint(QSize(0, 34));
        channelList_->addItem(item);
        if (channel.id == selected && selected != 0) channelList_->setCurrentItem(item);
    }
}

void MainWindow::onUsersChanged() {
    qInfo("VibeZ: participantes %d", static_cast<int>(controller_->users().size()));

    const auto& users = controller_->users();
    const quint32 selfId = controller_->sessionId();

    QVector<vibez::ui::PresenceUser> snapshot;
    snapshot.reserve(static_cast<qsizetype>(users.size()));
    for (const auto& user : users) {
        snapshot.push_back({user.id, QString::fromStdString(user.name), user.channel, user.sharing});
    }

    // The first snapshot describes the room as it already is when we join;
    // announcing it would fire one notification per participant.
    if (presencePrimed_ && tray_) {
        const auto delta = vibez::ui::DiffPresence(knownUsers_, snapshot, selfId);
        for (const auto& user : delta.joined) {
            notifyIfAway(QStringLiteral("Entrou na call"),
                         user.channel == 0
                             ? QStringLiteral("%1 entrou no servidor.").arg(user.name)
                             : QStringLiteral("%1 entrou em %2.").arg(user.name, channelName(user.channel)));
        }
        for (const auto& user : delta.startedSharing) {
            notifyIfAway(QStringLiteral("Tela compartilhada"),
                         QStringLiteral("%1 está compartilhando a tela.").arg(user.name));
        }
        for (const auto& user : delta.left) {
            notifyIfAway(QStringLiteral("Saiu da call"), QStringLiteral("%1 saiu.").arg(user.name));
        }
    }

    knownUsers_ = vibez::ui::IndexPresence(snapshot);
    presencePrimed_ = true;

    // Remember the channel chosen by the user so a reconnect can put them back
    // in it. A zero channel only means "not joined yet" (the server forgets the
    // channel on every new session), so it must not erase the intent.
    if (selfId != 0) {
        for (const auto& user : users) {
            if (user.id == selfId && user.channel != 0) {
                currentChannelId_ = user.channel;
                break;
            }
        }
    }

    // The stream we are watching may have ended: close the viewer instead of
    // leaving a frozen last frame behind (and close the extra windows).
    if (viewingUserId_ != 0) {
        const auto watched = std::find_if(users.begin(), users.end(), [this](const auto& user) {
            return user.id == viewingUserId_;
        });
        if (watched == users.end() || !watched->sharing) {
            const QString name = watched == users.end() ? QString() : QString::fromStdString(watched->name);
            appendLog(name.isEmpty() ? QStringLiteral("A transmissão terminou.")
                                     : QStringLiteral("A transmissão de %1 terminou.").arg(name));
            closeStreamViewer();
        }
    }

    applySavedUserAudio();
    refreshShareBanner();
    refreshMemberList();
}

void MainWindow::applySavedUserAudio() {
    const quint32 selfId = controller_->sessionId();
    const auto& users = controller_->users();
    QSet<quint32> present;
    present.reserve(static_cast<qsizetype>(users.size()));
    for (const auto& user : users) {
        present.insert(user.id);
        // The local user has no per-user playback controls.
        if (user.id == selfId || userAudioApplied_.contains(user.id)) continue;
        userAudioApplied_.insert(user.id);

        const QString name = QString::fromStdString(user.name);
        const auto saved = settings_.userAudio.constFind(name);
        if (saved == settings_.userAudio.constEnd()) continue;

        userVolumes_.insert(user.id, saved->voiceVolume);
        userScreenVolumes_.insert(user.id, saved->screenVolume);
        if (saved->muted) userPlaybackMuted_.insert(user.id);
        else userPlaybackMuted_.remove(user.id);

        controller_->setUserVolume(user.id, static_cast<float>(saved->voiceVolume) / 100.0F);
        controller_->setUserScreenVolume(user.id, static_cast<float>(saved->screenVolume) / 100.0F);
        controller_->setUserMuted(user.id, saved->muted);
    }
    // Forget ids that left, so a reconnecting participant (new id, same
    // nickname) gets the saved values again.
    QSet<quint32> stale = userAudioApplied_ - present;
    for (const quint32 id : stale) userAudioApplied_.remove(id);
}

void MainWindow::rememberUserAudio(const quint32 id) {
    if (id == 0 || id == controller_->sessionId()) return;

    QString name;
    for (const auto& user : controller_->users()) {
        if (user.id == id) {
            name = QString::fromStdString(user.name);
            break;
        }
    }
    if (name.isEmpty()) return;

    vibez::ui::UserAudioSettings audio;
    audio.voiceVolume = userVolumes_.value(id, 100);
    audio.screenVolume = userScreenVolumes_.value(id, 100);
    audio.muted = userPlaybackMuted_.contains(id);
    settings_.userAudio.insert(name, audio);
}

void MainWindow::onJoinSelectedChannel() {
    auto* item = channelList_->currentItem();
    if (!item) {
        appendLog(QStringLiteral("Selecione um canal na lista."));
        return;
    }
    const quint32 channelId = item->data(Qt::UserRole).toUInt();
    if (channelId == 0) return;
    for (const auto& user : controller_->users()) {
        if (user.id == controller_->sessionId() && user.channel == channelId) {
            appendLog(QStringLiteral("Você já está no canal ") + channelName(channelId) + QStringLiteral("."));
            return;
        }
    }
    if (!controller_->joinChannel(channelId)) {
        appendLog(QStringLiteral("Não foi possível entrar no canal."));
    } else {
        currentChannelId_ = channelId;
        appendLog(QStringLiteral("Entrando no canal %1…").arg(channelName(channelId)));
    }
}

void MainWindow::onCreateChannel() {
    const QString name = newChannelEdit_->text().trimmed();
    if (name.isEmpty()) return;
    if (name.toUtf8().size() > 64) {
        appendLog(QStringLiteral("O nome do canal deve ter no máximo 64 bytes."));
        return;
    }
    if (!controller_->createChannel(name)) {
        appendLog(QStringLiteral("Não foi possível criar o canal."));
        return;
    }
    appendLog(QStringLiteral("Criando canal \"%1\"…").arg(name));
    newChannelEdit_->clear();
}

void MainWindow::sendChat() {
    const QString text = chatInput_->toPlainText().trimmed();
    if (text.isEmpty()) return;
    if (text.toUtf8().size() > 1000) {
        appendLog(QStringLiteral("A mensagem do chat pode ter no máximo 1000 bytes."));
        return;
    }
    if (!controller_->sendChat(text)) {
        appendLog(QStringLiteral("Não foi possível enviar a mensagem."));
        return;
    }

    // The server echoes the message back with the session id; appendChat() is
    // what renders and stores it. That keeps ordering identical to the remote
    // view and avoids duplicating a message the echo already carries.
    chatInput_->clear();
}

void MainWindow::appendChat(const QString& author, const quint32 userId, const QString& text) {
    if (!chatView_) return;

    const bool mine = userId != 0 && userId == controller_->sessionId();
    const QString nickname = nicknameEdit_->text().trimmed();
    vibez::ui::ChatEntry entry;
    entry.timestamp = QDateTime::currentDateTime();
    entry.author = author;
    entry.self = mine;
    entry.text = text;

    const bool grouped = !chatEntries_.isEmpty() && vibez::ui::ShouldGroup(chatEntries_.constLast(), entry);
    chatEntries_.push_back(entry);
    if (chatEntries_.size() > 400) chatEntries_.remove(0, chatEntries_.size() - 400);

    chatView_->appendHtml(
        vibez::ui::ChatMessageHtml(entry, vibez::ui::theme::avatarColor(author).name(), nickname, grouped));
    chatView_->verticalScrollBar()->setValue(chatView_->verticalScrollBar()->maximum());
    chatStore_.append(chatServerKey(), chatHistoryChannel_, entry);

    // A mention is the only message that can interrupt the user; plain chatter
    // just raises the counter on the Chat tab.
    const bool mention = !mine && vibez::ui::Mentions(text, nickname);
    if (mention) {
        notifyIfAway(QStringLiteral("%1 mencionou você").arg(author), text);
    }
    if (chatStack_->currentWidget() != chatView_ || !windowInForeground()) {
        ++unreadChat_;
        updateChatBadge();
    }
}

void MainWindow::setChatMode(const bool log) {
    if (!chatStack_) return;
    {
        const QSignalBlocker chatBlocker(chatTabButton_);
        const QSignalBlocker logBlocker(logTabButton_);
        chatTabButton_->setChecked(!log);
        logTabButton_->setChecked(log);
    }
    chatStack_->setCurrentWidget(log ? static_cast<QWidget*>(logView_) : static_cast<QWidget*>(chatView_));
    if (!log) {
        unreadChat_ = 0;
        updateChatBadge();
        if (chatView_) chatView_->verticalScrollBar()->setValue(chatView_->verticalScrollBar()->maximum());
    }
}

QString MainWindow::chatServerKey() const {
    if (!serverKey_.isEmpty()) return serverKey_;
    // Before the first connection the key is derived from the fields so the
    // history of a server can be read even from the connect page.
    return QStringLiteral("%1:%2").arg(hostEdit_ ? hostEdit_->text().trimmed() : QString(),
                                       QString::number(portSpin_ ? portSpin_->value() : 0));
}

void MainWindow::updateChatBadge() {
    if (!chatTabButton_) return;
    chatTabButton_->setText(unreadChat_ > 0
                                ? QStringLiteral("Chat · %1").arg(unreadChat_ > 99 ? QStringLiteral("99+")
                                                                                  : QString::number(unreadChat_))
                                : QStringLiteral("Chat"));
    const bool unread = unreadChat_ > 0;
    if (chatTabButton_->property("unread").toBool() != unread) {
        chatTabButton_->setProperty("unread", unread);
        chatTabButton_->style()->unpolish(chatTabButton_);
        chatTabButton_->style()->polish(chatTabButton_);
        chatTabButton_->update();
    }
}

void MainWindow::rebuildChatView() {
    if (!chatView_) return;
    chatView_->clear();
    const QString nickname = nicknameEdit_->text().trimmed();
    for (qsizetype index = 0; index < chatEntries_.size(); ++index) {
        const bool grouped =
            index > 0 && vibez::ui::ShouldGroup(chatEntries_.at(index - 1), chatEntries_.at(index));
        const vibez::ui::ChatEntry& entry = chatEntries_.at(index);
        chatView_->appendHtml(vibez::ui::ChatMessageHtml(
            entry, vibez::ui::theme::avatarColor(entry.author).name(), nickname, grouped));
    }
    chatView_->verticalScrollBar()->setValue(chatView_->verticalScrollBar()->maximum());
}

void MainWindow::reloadChatForChannel(const quint32 channelId) {
    if (!chatView_ || channelId == 0) return;
    chatHistoryChannel_ = channelId;
    chatEntries_ = chatStore_.load(chatServerKey(), channelId, 200);
    rebuildChatView();
    unreadChat_ = 0;
    updateChatBadge();
    // Typing state belongs to the channel we just left.
    typingUsers_.clear();
    typingUntilMs_.clear();
    lastTypingSentMs_ = 0;
    refreshTypingIndicator();
    if (!chatEntries_.isEmpty()) {
        appendLog(QStringLiteral("Histórico local de %1 carregado (%2 mensagens).")
                      .arg(channelName(channelId))
                      .arg(chatEntries_.size()));
    }
}

void MainWindow::onTypingReceived(const quint32 userId, const QString& name) {
    if (userId == 0 || userId == controller_->sessionId() || name.isEmpty()) return;
    typingUsers_.insert(userId, name);
    typingUntilMs_.insert(userId, QDateTime::currentMSecsSinceEpoch() + 4000);
    refreshTypingIndicator();
}

void MainWindow::refreshTypingIndicator() {
    if (!typingStatus_) return;

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (auto it = typingUntilMs_.begin(); it != typingUntilMs_.end();) {
        if (it.value() <= now) {
            typingUsers_.remove(it.key());
            it = typingUntilMs_.erase(it);
        } else {
            ++it;
        }
    }

    if (typingUsers_.isEmpty()) {
        typingStatus_->clear();
        typingStatus_->setVisible(false);
        if (typingTimer_) typingTimer_->stop();
        return;
    }

    QStringList names = typingUsers_.values();
    names.sort(Qt::CaseInsensitive);
    QString text;
    if (names.size() == 1) {
        text = QStringLiteral("%1 está digitando…").arg(names.first());
    } else if (names.size() == 2) {
        text = QStringLiteral("%1 e %2 estão digitando…").arg(names.at(0), names.at(1));
    } else {
        text = QStringLiteral("%1, %2 e mais %3 estão digitando…")
                   .arg(names.at(0), names.at(1))
                   .arg(names.size() - 2);
    }
    typingStatus_->setText(text);
    typingStatus_->setVisible(true);
    if (typingTimer_ && !typingTimer_->isActive()) typingTimer_->start();
}

void MainWindow::toggleMicrophone(const bool active) {
    muted_ = !active;
    if (!controller_->isRunning()) {
        refreshMicButton();
        return;
    }
    if (!controller_->setMuted(muted_)) {
        appendLog(QStringLiteral("Falha ao enviar o estado do microfone."));
    } else if (pushToTalkEnabled_) {
        // Push-to-talk keeps the engine muted until the key is held; the button
        // only decides whether the user is allowed to transmit at all.
        setPushToTalkHeld(false);
        appendLog(muted_ ? QStringLiteral("Microfone desativado; push-to-talk ignorado.")
                         : QStringLiteral("Push-to-talk ativo: segure %1 para falar.")
                               .arg(settings_.pushToTalk.shortcut));
    } else {
        appendLog(muted_ ? QStringLiteral("Microfone silenciado.") : QStringLiteral("Microfone ativado."));
    }
    refreshMicButton();
}

void MainWindow::toggleSharing(const bool sharing) {
    if (!controller_->isRunning()) {
        const QSignalBlocker blocker(shareButton_);
        shareButton_->setChecked(false);
        return;
    }

    if (sharing) {
        vibez::ui::ShareDialog dialog(settings_, shareSource_, vibez::video::H264Encoder::Available(),
                                      controller_->serverSupportsH264(), this);
        if (dialog.exec() != QDialog::Accepted) {
            const QSignalBlocker blocker(shareButton_);
            shareButton_->setChecked(false);
            return;
        }
        if (!dialog.hasSource()) {
            appendLog(QStringLiteral("Nenhuma fonte disponível para compartilhar."));
            const QSignalBlocker blocker(shareButton_);
            shareButton_->setChecked(false);
            return;
        }
        shareSource_ = dialog.source();
        shareFps_ = dialog.fps();
        shareJpegQuality_ = dialog.jpegQuality();
        shareMaxWidth_ = dialog.maxWidth();
        shareBitrateMbps_ = dialog.bitrateMbps();
        shareSystemAudio_ = dialog.shareSystemAudio();
        settings_.video.preferH264 = dialog.preferH264();
        settings_.video.captureCursor = dialog.captureCursor();
        dialog.releasePreview();
        controller_->setVideoBitrate(shareBitrateMbps_ * 1000000.0);
        // Remember the per-share choices as the new defaults.
        settings_.video.fps = shareFps_;
        settings_.video.jpegQuality = shareJpegQuality_;
        settings_.video.maxWidth = shareMaxWidth_;
        settings_.video.bitrateMbps = shareBitrateMbps_;
        settings_.audio.shareSystemAudio = shareSystemAudio_;
        settings_.Save();
        shareEncodeScale_ = 1.0;
        shareFrameBytes_ = 0;
        lastShareImage_ = {};
        lastShareNv12_ = {};
        nv12FallbackLogged_ = false;
        lastShareSentAt_ = {};
        companionFrameCounter_ = 0;
        h264DecodeBroken_ = false;
        h264EncodeSize_ = {};
        h264Encoder_.reset();
        screenCapture_.SetCursorCapture(settings_.video.captureCursor);
        // WGC delivers frames already paced to the chosen FPS; asking the window
        // to encode as soon as one arrives removes up to a timer tick of latency
        // from every frame. The callback runs on a WinRT pool thread and may
        // still be in flight while the window is torn down, so it marshals
        // through the application object (which outlives every window) and
        // re-checks the window on the UI thread.
        screenCapture_.SetFrameCallback([guard = QPointer<MainWindow>(this)] {
            QMetaObject::invokeMethod(qApp, [guard] {
                if (guard) guard->captureScreenFrame();
            }, Qt::QueuedConnection);
        });
        // H.264 needs an encoder MFT on this machine and a server that accepted
        // the capability. Otherwise the share silently stays on JPEG.
        h264Sharing_ = settings_.video.preferH264 && vibez::video::H264Encoder::Available() &&
                       controller_->serverSupportsH264();
        // The H.264 path converts BGRA to NV12 on the GPU and scales down there,
        // so the encoder never touches the full monitor resolution. The JPEG
        // share keeps the QImage path and never pays for the conversion.
        screenCapture_.SetNv12MaxWidth(shareMaxWidth_);
        screenCapture_.SetNv12Enabled(h264Sharing_);
        sharedScreen_ = nullptr;

        QString captureError;
        // The GPU toggle only applies to monitor capture: a single window can
        // only be captured through Windows Graphics Capture, so the GDI path
        // is never offered for it.
        const bool gpuCapture = settings_.video.captureGpu;
        const bool wgc = (gpuCapture || shareSource_.kind != vibez::capture::Source::Kind::Monitor) &&
                         screenCapture_.Start(shareSource_, shareFps_, captureError);
        QSize size;
        if (wgc) {
            size = vibez::capture::SourceSize(shareSource_);
            appendLog(QStringLiteral("Compartilhando %1 · captura pelo Windows Graphics Capture.")
                          .arg(vibez::capture::DescribeSource(shareSource_)));
        } else if (shareSource_.kind == vibez::capture::Source::Kind::Monitor) {
            // GDI fallback: old Windows builds, a blocked capture policy or the
            // user disabling the GPU acceleration keep sharing working.
            QScreen* screen = nullptr;
            const auto monitors = vibez::capture::ListMonitors();
            for (const auto& monitor : monitors) {
                if (monitor.index != shareSource_.monitorIndex) continue;
                for (QScreen* candidate : QGuiApplication::screens()) {
                    if (candidate->name() == monitor.deviceName) {
                        screen = candidate;
                        break;
                    }
                }
                break;
            }
            if (screen == nullptr) screen = QGuiApplication::primaryScreen();
            if (screen == nullptr) {
                appendLog(QStringLiteral("Nenhuma tela disponível para compartilhar."));
                const QSignalBlocker blocker(shareButton_);
                shareButton_->setChecked(false);
                return;
            }
            sharedScreen_ = screen;
            size = screen->size();
            const QString reason = gpuCapture
                                       ? QStringLiteral("Windows Graphics Capture indisponível: %1").arg(captureError)
                                       : QStringLiteral("aceleração de hardware desativada nas configurações");
            appendLog(QStringLiteral("Captura pela tela %1 (GDI); %2.").arg(screen->name(), reason));
        } else {
            appendLog(QStringLiteral("Não foi possível capturar %1: %2")
                          .arg(vibez::capture::DescribeSource(shareSource_), captureError));
            const QSignalBlocker blocker(shareButton_);
            shareButton_->setChecked(false);
            return;
        }
        if (size.isEmpty()) size = QGuiApplication::primaryScreen()->size();
        QString audioError;
        if (!controller_->setSystemAudioEnabled(shareSystemAudio_, audioError)) {
            appendLog(QStringLiteral("Não foi possível capturar o som do computador: ") + audioError);
            screenCapture_.Stop();
            sharedScreen_ = nullptr;
            const QSignalBlocker blocker(shareButton_);
            shareButton_->setChecked(false);
            return;
        }
        if (!controller_->setSharing(true, static_cast<quint16>(size.width()), static_cast<quint16>(size.height()))) {
            QString ignored;
            controller_->setSystemAudioEnabled(false, ignored);
            screenCapture_.Stop();
            sharedScreen_ = nullptr;
            appendLog(QStringLiteral("Não foi possível anunciar o compartilhamento."));
            const QSignalBlocker blocker(shareButton_);
            shareButton_->setChecked(false);
            return;
        }
        sharing_ = true;
        forceKeyframe_ = true;
        shareWidth_ = static_cast<quint16>(size.width());
        shareHeight_ = static_cast<quint16>(size.height());
        shareEncoderFailed_ = false;
        startShareEncodeWorker();
        shareTimer_->start(std::max(1, 1000 / std::max(1, shareFps_)));
        appendLog(QStringLiteral("Transmitindo em %1×%2 a %3 FPS (%4).")
                      .arg(size.width())
                      .arg(size.height())
                      .arg(shareFps_)
                      .arg(h264Sharing_ ? QStringLiteral("H.264") : QStringLiteral("JPEG")));
    } else {
        releaseCapture();
        h264Sharing_ = false;
        h264Encoder_.reset();
        h264EncodeSize_ = {};
        shareWidth_ = 0;
        shareHeight_ = 0;
        QString ignored;
        controller_->setSystemAudioEnabled(false, ignored);
        controller_->setSharing(false, 0, 0);
        sharing_ = false;
        forceKeyframe_ = false;
        appendLog(QStringLiteral("Compartilhamento encerrado."));
    }
    refreshShareButtons();
}

// Stops the pacer and the capture backend. The announced sharing state and
// `sharing_` stay as they are, because callers reach here from paths that
// already reset them (or that only want the devices released).
void MainWindow::releaseCapture() {
    if (shareTimer_) shareTimer_->stop();
    // Drop the capture callback before joining the capture thread so no frame
    // can queue another encode after the share is gone.
    screenCapture_.SetFrameCallback({});
    stopShareEncodeWorker();
    screenCapture_.Stop();
    sharedScreen_ = nullptr;
    lastShareImage_ = {};
    lastShareNv12_ = {};
    lastShareSentAt_ = {};
}

void MainWindow::startShareEncodeWorker() {
    stopShareEncodeWorker();
    {
        std::lock_guard lock(shareEncodeMutex_);
        shareEncodeStopping_ = false;
        shareEncodeQueue_.clear();
    }
    shareEncodeThread_ = std::thread([this] {
        [[maybe_unused]] const ComThreadScope com;
        while (true) {
            ShareEncodeJob job;
            {
                std::unique_lock lock(shareEncodeMutex_);
                shareEncodeReady_.wait(lock, [this] { return shareEncodeStopping_ || !shareEncodeQueue_.empty(); });
                if (shareEncodeStopping_) return;
                job = std::move(shareEncodeQueue_.front());
                shareEncodeQueue_.pop_front();
            }

            QImage image = job.image;
            const auto nv12 = job.nv12;

            // NV12 straight from the GPU feeds the encoder without the CPU
            // colour conversion or the extra full-frame copy. The static check
            // runs on the raw planes, before any encoding work is spent.
            if (nv12 && !nv12->Empty() && job.useH264 && !shareEncoderFailed_) {
                if (shouldSkipFrameNv12(nv12, job.keyframe)) continue;
                const auto result = sendH264FrameNv12(*nv12, job.keyframe, job.fps, job.bitrateMbps);
                if (result != ShareFrameResult::EncoderFailed) {
                    if (result == ShareFrameResult::Sent) {
                        lastShareSentAt_ = std::chrono::steady_clock::now();
                    } else {
                        // The encoder still owes a picture; do not let the static
                        // check swallow the next frame before it can be flushed.
                        lastShareNv12_.reset();
                    }
                    // The companion only feeds the browser and legacy clients.
                    // The server tells us when nobody needs it, so a channel of
                    // H.264-native peers stays bandwidth-cheap.
                    maybeSendCompanionNv12(*nv12, job.jpegQuality, job.fps);
                    continue;
                }
                // The encoder rejected the frame: drop to JPEG for the rest of
                // the share. The NV12 buffer seeds the fallback so the capture
                // round-trip is not lost.
                shareEncoderFailed_ = true;
                h264Encoder_.reset();
                h264EncodeSize_ = {};
                image = ImageFromNv12(*nv12);
                QMetaObject::invokeMethod(this, [this] {
                    h264Sharing_ = false;
                    appendLog(QStringLiteral("Encoder H.264 indisponível; continuando em JPEG."));
                }, Qt::QueuedConnection);
            } else if (nv12 && !nv12->Empty() && image.isNull()) {
                // H.264 was turned off mid-share but the capture still delivers
                // NV12; materialise one picture so the JPEG path can carry on.
                image = ImageFromNv12(*nv12);
            }

            if (job.maxWidth > 0 && image.width() > job.maxWidth) {
                image = image.scaledToWidth(job.maxWidth, Qt::SmoothTransformation);
            }
            if (image.isNull()) continue;
            if (image.format() != QImage::Format_ARGB32) image = image.convertToFormat(QImage::Format_ARGB32);
            // Re-encoding a picture that did not change only burns CPU and
            // uplink; a keyframe request or the periodic refresh still goes
            // through, so a late viewer is never left with a stale stage.
            if (shouldSkipFrame(image, job.keyframe)) continue;

            if (job.useH264 && !shareEncoderFailed_) {
                const auto result = sendH264Frame(image, job.keyframe, job.fps, job.bitrateMbps);
                if (result != ShareFrameResult::EncoderFailed) {
                    if (result == ShareFrameResult::Sent) {
                        lastShareSentAt_ = std::chrono::steady_clock::now();
                    } else {
                        lastShareImage_ = {};
                    }
                    // The companion only feeds the browser and legacy clients.
                    // The server tells us when nobody needs it, so a channel of
                    // H.264-native peers stays bandwidth-cheap.
                    maybeSendCompanion(image, job.maxWidth, job.jpegQuality, job.fps);
                    continue;
                }
                shareEncoderFailed_ = true;
                h264Encoder_.reset();
                h264EncodeSize_ = {};
                QMetaObject::invokeMethod(this, [this] {
                    h264Sharing_ = false;
                    appendLog(QStringLiteral("Encoder H.264 indisponível; continuando em JPEG."));
                }, Qt::QueuedConnection);
            }

            const auto fps = job.fps > 0 ? job.fps : 10;
            // Follow the congestion-controlled target instead of the configured
            // ceiling: on a backed-off link the encoder must not keep producing
            // 8 Mbps frames that the pacer would only drop afterwards.
            const auto ceiling = (std::max)(500000.0, job.bitrateMbps * 1000000.0);
            const auto target = controller_ ? controller_->videoBitrateTarget() : ceiling;
            const auto bitrate = std::clamp(target, 500000.0, ceiling);
            const auto budget = static_cast<std::size_t>(bitrate / 8.0 / fps * (job.keyframe ? 2.0 : 1.05));
            const auto frameLimit = (std::min)((std::max)(budget, static_cast<std::size_t>(12 * 1024)),
                                               vibez::protocol::kMaxVideoFrameBytes);
            QByteArray jpeg;
            int quality = job.jpegQuality;
            double scale = std::clamp(shareEncodeScale_, 0.30, 1.0);
            if (shareFrameBytes_ > 0 && shareFrameBytes_ < static_cast<qsizetype>(frameLimit * 2 / 3)) {
                scale = (std::min)(1.0, scale * 1.08);
            }
            qsizetype previousSize = 0;
            for (int attempt = 0; attempt < 3; ++attempt) {
                QImage candidate = image;
                if (scale < 0.999) {
                    candidate = image.scaled((std::max)(1, static_cast<int>(image.width() * scale)),
                                             (std::max)(1, static_cast<int>(image.height() * scale)),
                                             Qt::KeepAspectRatio,
                                             attempt == 0 ? Qt::SmoothTransformation : Qt::FastTransformation);
                }
                QByteArray encoded;
                QBuffer buffer(&encoded);
                buffer.open(QIODevice::WriteOnly);
                if (!candidate.save(&buffer, "JPG", quality)) break;
                jpeg = std::move(encoded);
                if (jpeg.size() <= static_cast<qsizetype>(frameLimit)) break;
                if (attempt > 0 && jpeg.size() >= previousSize) break;
                previousSize = jpeg.size();
                const double ratio = static_cast<double>(frameLimit) / static_cast<double>(jpeg.size());
                if (quality > 35 && ratio > 0.7) quality = (std::max)(35, quality - 10);
                else scale = std::clamp(scale * std::sqrt((std::max)(0.20, ratio)), 0.30, 1.0);
            }
            shareEncodeScale_ = scale;
            if (jpeg.isEmpty() || jpeg.size() > static_cast<qsizetype>(frameLimit)) continue;
            shareFrameBytes_ = jpeg.size();
            if (controller_->sendScreenFrame(jpeg, job.keyframe)) {
                lastShareSentAt_ = std::chrono::steady_clock::now();
            }
        }
    });
}

void MainWindow::stopShareEncodeWorker() {
    {
        std::lock_guard lock(shareEncodeMutex_);
        shareEncodeStopping_ = true;
        shareEncodeQueue_.clear();
    }
    shareEncodeReady_.notify_all();
    if (shareEncodeThread_.joinable()) shareEncodeThread_.join();
}

// A static screen used to be re-encoded (and the browser re-fed) on every tick.
// Detecting an identical picture keeps the encoder, the pacer and the uplink
// idle; a keyframe request and the periodic refresh always go through.
bool MainWindow::shouldSkipFrame(const QImage& image, const bool keyframe) {
    const auto now = std::chrono::steady_clock::now();
    const bool refreshDue = lastShareSentAt_.time_since_epoch().count() == 0 ||
                            now - lastShareSentAt_ >= std::chrono::milliseconds(kStaticRefreshMs);
    const bool comparable = !keyframe && !refreshDue && !lastShareImage_.isNull() &&
                            lastShareImage_.size() == image.size() &&
                            lastShareImage_.format() == image.format();
    if (comparable &&
        vibez::video::SamePixels(lastShareImage_.constBits(), lastShareImage_.bytesPerLine(),
                                 image.constBits(), image.bytesPerLine(), image.width(), image.height(),
                                 image.depth() / 8)) {
        return true;
    }
    // QImage is implicitly shared: this only retains the buffer, it is not a
    // pixel copy. The send timestamp is updated only when a frame really goes
    // out, so a failed send is retried on the next tick instead of waiting for
    // the refresh interval.
    lastShareImage_ = image;
    lastShareNv12_.reset();
    return false;
}

// NV12 counterpart of shouldSkipFrame. The GPU buffer is already shared, so
// retaining it costs nothing beyond keeping one frame alive; comparing the whole
// plane set also catches a colour-only change that the luma would hide.
bool MainWindow::shouldSkipFrameNv12(const vibez::capture::Nv12FramePtr& frame, const bool keyframe) {
    const auto now = std::chrono::steady_clock::now();
    const bool refreshDue = lastShareSentAt_.time_since_epoch().count() == 0 ||
                            now - lastShareSentAt_ >= std::chrono::milliseconds(kStaticRefreshMs);
    const bool comparable = !keyframe && !refreshDue && lastShareNv12_ && !lastShareNv12_->Empty() &&
                            lastShareNv12_->width == frame->width &&
                            lastShareNv12_->height == frame->height &&
                            lastShareNv12_->bytes.size() == frame->bytes.size();
    if (comparable && std::memcmp(lastShareNv12_->bytes.data(), frame->bytes.data(),
                                  frame->bytes.size()) == 0) {
        return true;
    }
    lastShareNv12_ = frame;
    lastShareImage_ = {};
    return false;
}

void MainWindow::captureScreenFrame() {
    if (!sharing_ || !controller_->isRunning()) return;

    // The shared window can be closed and the display can change; both end the
    // capture on its own. Stop cleanly and tell the user instead of silently
    // freezing the last frame.
    QString failure;
    if (screenCapture_.takeFailure(failure)) {
        appendLog(QStringLiteral("Compartilhamento interrompido: %1.").arg(failure));
        const QSignalBlocker blocker(shareButton_);
        shareButton_->setChecked(false);
        toggleSharing(false);
        return;
    }

    QImage image;
    vibez::capture::Nv12FramePtr nv12;
    if (screenCapture_.running()) {
        // The GPU NV12 path is preferred when enabled; when the driver refused
        // it (or the source is a region) the QImage fallback takes over
        // transparently for the next frames.
        if (screenCapture_.Nv12Enabled()) {
            const bool fresh = screenCapture_.TakeLatestNv12(nv12);
            // A keyframe was requested (a viewer joined or a decoder lost sync):
            // resend the last NV12 frame instead of waiting for a visible change.
            if (!fresh && forceKeyframe_) screenCapture_.PeekLastNv12(nv12);
            if (nv12 && nv12->Empty()) nv12.reset();
        }
        if (!nv12) {
            if (!screenCapture_.TakeLatest(image)) {
                if (!forceKeyframe_ || !screenCapture_.PeekLast(image)) return;
            }
            if (screenCapture_.Nv12Enabled() && screenCapture_.Nv12Failed() && !nv12FallbackLogged_) {
                nv12FallbackLogged_ = true;
                appendLog(QStringLiteral("Conversão NV12 na GPU indisponível; usando o caminho BGRA."));
            }
        }
    } else {
        if (sharedScreen_ == nullptr) return;
        image = sharedScreen_->grabWindow(0).toImage();
        if (image.isNull()) return;
    }
    if (shareEncodeThread_.joinable()) {
        ShareEncodeJob job;
        job.image = image;
        job.nv12 = nv12;
        job.keyframe = forceKeyframe_;
        job.useH264 = h264Sharing_;
        job.fps = shareFps_;
        job.jpegQuality = shareJpegQuality_;
        job.maxWidth = shareMaxWidth_;
        job.bitrateMbps = shareBitrateMbps_;
        forceKeyframe_ = false;
        {
            std::lock_guard lock(shareEncodeMutex_);
            if (shareEncodeStopping_) return;
            if (!shareEncodeQueue_.empty()) {
                job.keyframe = job.keyframe || shareEncodeQueue_.back().keyframe;
                shareEncodeQueue_.clear();
            }
            shareEncodeQueue_.push_back(std::move(job));
        }
        shareEncodeReady_.notify_one();
        return;
    }
    // No encode worker (unexpected during a share): materialise one picture so
    // the synchronous path below still works with the NV12 capture.
    if (nv12 && image.isNull()) image = ImageFromNv12(*nv12);
    if (shareMaxWidth_ > 0 && image.width() > shareMaxWidth_) {
        image = image.scaledToWidth(shareMaxWidth_, Qt::SmoothTransformation);
    }
    if (image.isNull()) return;
    if (image.format() != QImage::Format_ARGB32) image = image.convertToFormat(QImage::Format_ARGB32);
    if (shouldSkipFrame(image, forceKeyframe_)) return;

    if (h264Sharing_) {
        const auto result = sendH264Frame(image, forceKeyframe_, shareFps_, shareBitrateMbps_);
        if (result != ShareFrameResult::EncoderFailed) {
            if (result == ShareFrameResult::Sent) {
                lastShareSentAt_ = std::chrono::steady_clock::now();
            } else {
                lastShareImage_ = {};
            }
            forceKeyframe_ = false;
            maybeSendCompanion(image, shareMaxWidth_, shareJpegQuality_, shareFps_);
            return;
        }
        h264Sharing_ = false;
        h264Encoder_.reset();
        h264EncodeSize_ = {};
        appendLog(QStringLiteral("Encoder H.264 indisponível; continuando em JPEG."));
    }

    const auto fps = shareFps_ > 0 ? shareFps_ : 10;
    const bool keyframe = forceKeyframe_;
    const auto ceiling = (std::max)(500000.0, shareBitrateMbps_ * 1000000.0);
    const auto target = controller_ ? controller_->videoBitrateTarget() : ceiling;
    const auto bitrate = std::clamp(target, 500000.0, ceiling);
    // The budget follows the congestion-controlled target exactly (plus a tiny
    // margin) so the pacer never has more data queued than it can actually
    // send. A global floor used to allow 64 KB frames against a 4 Mbps
    // channel, which made the sender drop two thirds of the frames.
    const auto budget = static_cast<std::size_t>(bitrate / 8.0 / fps * (keyframe ? 2.0 : 1.05));
    const auto frameLimit = (std::min)((std::max)(budget, static_cast<std::size_t>(12 * 1024)),
                                       vibez::protocol::kMaxVideoFrameBytes);

    QByteArray jpeg;
    int quality = shareJpegQuality_;
    double scale = std::clamp(shareEncodeScale_, 0.30, 1.0);
    // Recover detail when the previous frame had plenty of room to grow.
    if (shareFrameBytes_ > 0 && shareFrameBytes_ < static_cast<qsizetype>(frameLimit * 2 / 3)) {
        scale = (std::min)(1.0, scale * 1.08);
    }

    qsizetype previousSize = 0;
    for (int attempt = 0; attempt < 3; ++attempt) {
        QImage candidate = image;
        if (scale < 0.999) {
            candidate = image.scaled((std::max)(1, static_cast<int>(image.width() * scale)),
                                     (std::max)(1, static_cast<int>(image.height() * scale)),
                                     Qt::KeepAspectRatio,
                                     attempt == 0 ? Qt::SmoothTransformation : Qt::FastTransformation);
        }
        QByteArray encoded;
        QBuffer buffer(&encoded);
        buffer.open(QIODevice::WriteOnly);
        if (!candidate.save(&buffer, "JPG", quality)) return;
        jpeg = std::move(encoded);
        if (jpeg.size() <= static_cast<qsizetype>(frameLimit)) break;
        // Stop early instead of burning the frame interval when we are not
        // making progress.
        if (attempt > 0 && jpeg.size() >= previousSize) break;
        previousSize = jpeg.size();
        // Spend quality first, then resolution; the screen stays readable while
        // the bitrate stays bounded.
        const double ratio = static_cast<double>(frameLimit) / static_cast<double>(jpeg.size());
        if (quality > 35 && ratio > 0.7) {
            quality = (std::max)(35, quality - 10);
        } else {
            scale = std::clamp(scale * std::sqrt((std::max)(0.20, ratio)), 0.30, 1.0);
        }
    }
    shareEncodeScale_ = scale;
    if (jpeg.isEmpty() || jpeg.size() > static_cast<qsizetype>(frameLimit)) return;
    shareFrameBytes_ = jpeg.size();

    if (controller_->sendScreenFrame(jpeg, keyframe)) {
        forceKeyframe_ = false;
        lastShareSentAt_ = std::chrono::steady_clock::now();
    }
}

bool MainWindow::prepareH264Encoder(const int width, const int height, const int configuredFps,
                                    const int configuredBitrateMbps, const bool keyframe) {
    const int fps = (std::max)(1, configuredFps);
    const auto ceiling = (std::max)(500000.0, configuredBitrateMbps * 1000000.0);
    const auto target = controller_ ? controller_->videoBitrateTarget() : ceiling;
    const int bitrate = static_cast<int>(std::clamp(target, 500000.0, ceiling));
    const QSize size(width, height);
    if (!h264Encoder_ || h264EncodeSize_ != size) {
        h264Encoder_ = std::make_unique<vibez::video::H264Encoder>();
        if (!h264Encoder_->Initialize(width, height, fps, bitrate)) return false;
        h264EncodeSize_ = size;
        h264Encoder_->RequestKeyframe();
    } else {
        // Keep the MFT CBR target in sync with ABR/TCP backoff, including on a
        // keyframe, otherwise a backed-off link keeps receiving full-rate IDRs.
        h264Encoder_->SetBitrate(bitrate);
        if (keyframe) h264Encoder_->RequestKeyframe();
    }
    return true;
}

MainWindow::ShareFrameResult MainWindow::publishEncoded(vibez::video::EncodedFrame& encoded,
                                                        const bool keyframe) {
    if (encoded.data.empty()) return ShareFrameResult::Buffered; // wait one tick
    const QByteArray payload(reinterpret_cast<const char*>(encoded.data.data()),
                             static_cast<qsizetype>(encoded.data.size()));
    // Media Foundation encoders do not all set MFSampleExtension_CleanPoint
    // consistently. The receiver gates H.264 decode on the transport keyframe
    // bit, so a real IDR mislabeled as a delta leaves a newly opened client
    // waiting forever. Inspect the access unit itself and repair the flag.
    bool containsIdr = false;
    for (const auto& nal : vibez::net::SplitAnnexB(encoded.data)) {
        if (nal.type == 5) {
            containsIdr = true;
            break;
        }
    }
    // A failed enqueue is a transport problem (reconnect, congested queue), not
    // an encoder problem: keep H.264 and retry on the next frame instead of
    // downgrading the whole share to JPEG.
    if (controller_->sendScreenFrame(payload, encoded.keyframe || keyframe || containsIdr,
                                     vibez::client::VideoCodec::H264)) {
        shareFrameBytes_ = payload.size();
    }
    return ShareFrameResult::Sent;
}

MainWindow::ShareFrameResult MainWindow::sendH264Frame(const QImage& image, const bool keyframe,
                                                       const int configuredFps, const int configuredBitrateMbps) {
    if (image.isNull()) return ShareFrameResult::Buffered;
    // H.264 needs even dimensions; the capture size is only cropped by at most
    // one pixel, which is invisible and keeps the encoder happy.
    const int width = image.width() - (image.width() % 2);
    const int height = image.height() - (image.height() % 2);
    if (width < 16 || height < 16) return ShareFrameResult::EncoderFailed;
    if (!prepareH264Encoder(width, height, configuredFps, configuredBitrateMbps, keyframe)) {
        return ShareFrameResult::EncoderFailed;
    }

    QImage frame = image;
    if (frame.width() != width || frame.height() != height) {
        frame = frame.copy(0, 0, width, height);
    }
    std::vector<std::uint8_t> nv12;
    vibez::video::BgraToNv12(frame.constBits(), width, height, frame.bytesPerLine(), nv12);

    vibez::video::EncodedFrame encoded;
    if (!h264Encoder_->Encode(nv12.data(), width, encoded)) return ShareFrameResult::EncoderFailed;
    return publishEncoded(encoded, keyframe);
}

MainWindow::ShareFrameResult MainWindow::sendH264FrameNv12(const vibez::capture::Nv12Frame& frame,
                                                           const bool keyframe, const int configuredFps,
                                                           const int configuredBitrateMbps) {
    if (frame.Empty()) return ShareFrameResult::Buffered;
    // The GPU converter already produces even dimensions and a tightly packed
    // stride, so the encoder can read the buffer as-is.
    if (frame.width < 16 || frame.height < 16 || frame.stride < frame.width) {
        return ShareFrameResult::EncoderFailed;
    }
    const auto needed = static_cast<std::size_t>(frame.width) * static_cast<std::size_t>(frame.height) * 3 / 2;
    if (frame.bytes.size() < needed) return ShareFrameResult::EncoderFailed;
    if (!prepareH264Encoder(frame.width, frame.height, configuredFps, configuredBitrateMbps, keyframe)) {
        return ShareFrameResult::EncoderFailed;
    }

    vibez::video::EncodedFrame encoded;
    if (!h264Encoder_->Encode(frame.bytes.data(), frame.stride, encoded)) {
        return ShareFrameResult::EncoderFailed;
    }
    return publishEncoded(encoded, keyframe);
}

void MainWindow::maybeSendCompanion(const QImage& image, const int maxWidth, const int quality,
                                    const int captureFps) {
    // Send every frame when the capture rate is already at or below the target;
    // otherwise decimate so the companion never exceeds the target rate. The
    // server hint flips between "a viewer needs this" and "nobody does".
    const int target = controller_->companionNeeded() ? kCompanionActiveFps : kCompanionIdleFps;
    const int fps = (std::max)(1, captureFps);
    const int interval = (std::max)(1, (fps + target - 1) / target);
    if (++companionFrameCounter_ < interval) return;
    companionFrameCounter_ = 0;
    sendJpegCompanion(image, maxWidth, quality);
}

void MainWindow::maybeSendCompanionNv12(const vibez::capture::Nv12Frame& frame, const int quality,
                                        const int captureFps) {
    // Same decimation as the QImage path: the NV12->BGRA conversion for the
    // JPEG companion only runs when a browser or legacy client actually needs a
    // picture, so the hot H.264 frames stay untouched.
    const int target = controller_->companionNeeded() ? kCompanionActiveFps : kCompanionIdleFps;
    const int fps = (std::max)(1, captureFps);
    const int interval = (std::max)(1, (fps + target - 1) / target);
    if (++companionFrameCounter_ < interval) return;
    companionFrameCounter_ = 0;
    const QImage image = ImageFromNv12(frame);
    if (image.isNull()) return;
    sendJpegCompanion(image, frame.width, quality);
}

void MainWindow::sendJpegCompanion(const QImage& image, const int configuredMaxWidth, const int configuredQuality) {
    if (image.isNull()) return;
    // The companion only has to keep the browser and legacy clients readable,
    // so it stays small and cheap. H.264 viewers ignore it.
    const int maxWidth = (std::max)(320, (std::min)(configuredMaxWidth > 0 ? configuredMaxWidth : 960, 960));
    QImage frame = image;
    if (frame.width() > maxWidth) frame = frame.scaledToWidth(maxWidth, Qt::FastTransformation);
    QByteArray jpeg;
    QBuffer buffer(&jpeg);
    buffer.open(QIODevice::WriteOnly);
    const int quality = (std::max)(30, (std::min)(configuredQuality, 60));
    if (!frame.save(&buffer, "JPG", quality)) return;
    controller_->sendScreenFrame(jpeg, false, vibez::client::VideoCodec::JpegCompat);
}

void MainWindow::onVideoFrameReceived(const quint32 senderId, const QByteArray& payload, const int codec,
                                      const bool keyframe, const bool discontinuity) {
    // Only the stream the user chose is decoded and painted. Other senders are
    // ignored until a participant card or the banner opens their viewer, which
    // keeps the client cheap when several people share at once.
    if (!streamViewer_ || senderId == 0 || senderId != viewingUserId_) return;

    if (videoDecodeThread_.joinable()) {
        VideoDecodeJob job;
        job.senderId = senderId;
        job.payload = payload;
        job.codec = codec;
        job.keyframe = keyframe;
        const bool h264Stream = codec == static_cast<int>(vibez::client::VideoCodec::H264);
        if (h264Stream) {
            for (const auto& user : controller_->users()) {
                if (user.id == senderId) {
                    job.width = static_cast<int>(user.shareWidth);
                    job.height = static_cast<int>(user.shareHeight);
                    break;
                }
            }
        }
        bool dropped = false;
        {
            std::lock_guard lock(videoDecodeMutex_);
            if (videoDecodeStopping_) return;
            if (videoDecodeQueue_.size() >= 2) {
                videoDecodeQueue_.pop_front();
                dropped = true;
            }
            job.discontinuity = dropped || (h264Stream && discontinuity);
            videoDecodeQueue_.push_back(std::move(job));
        }
        videoDecodeReady_.notify_one();
        // The missing frame may be the reference of everything that follows;
        // ask for a keyframe instead of letting the decoder paint garbage. A
        // gap flagged by the reassembler is the same situation for H.264, but a
        // keyframe that carries the gap needs no recovery.
        if (dropped || (h264Stream && discontinuity && !keyframe)) requestKeyframeThrottled(senderId);
        return;
    }

    const bool h264 = codec == static_cast<int>(vibez::client::VideoCodec::H264);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    QImage image;
    if (h264) {
        if (h264DecodeBroken_) return;
        if (!h264Decoder_) h264Decoder_ = std::make_unique<vibez::video::H264Decoder>();
        // A gap breaks the reference chain; decoding the dependent frame would
        // only paint garbage, so drop it and let the keyframe request recover.
        if (discontinuity && !keyframe) {
            h264Decoder_->Reset();
            lastH264FrameMs_ = 0;
            requestKeyframeThrottled(senderId);
            return;
        }
        int width = 0;
        int height = 0;
        for (const auto& user : controller_->users()) {
            if (user.id == senderId) {
                width = static_cast<int>(user.shareWidth);
                height = static_cast<int>(user.shareHeight);
                break;
            }
        }
        if (width > 0 && height > 0) h264Decoder_->SetStreamSize(width, height);
        vibez::video::DecodedFrame decoded;
        const auto status = h264Decoder_->DecodeFrame(
            reinterpret_cast<const std::uint8_t*>(payload.constData()),
            static_cast<std::size_t>(payload.size()), decoded);
        if (status == vibez::video::H264Decoder::DecodeStatus::Failed) {
            // Wait for the next keyframe instead of tearing the viewer down;
            // a single lost reference frame is normal on UDP. Let the JPEG
            // companion cover the gap until the encoder answers.
            lastH264FrameMs_ = 0;
            h264Decoder_->Reset();
            requestKeyframeThrottled(senderId);
            return;
        }
        // `Pending` only means the pipeline still owes a picture; asking for a
        // keyframe here would make the sender emit an IDR on every tick.
        if (status == vibez::video::H264Decoder::DecodeStatus::Pending) return;
        image = ImageFromBgra(std::move(decoded.bgra), decoded.width, decoded.height);
        if (image.isNull()) {
            h264DecodeBroken_ = true;
            lastH264FrameMs_ = 0;
            appendLog(QStringLiteral("Falha ao decodificar o vídeo H.264; usando o quadro JPEG."));
            return;
        }
        lastH264FrameMs_ = now;
    } else {
        // A modern sender also emits a low-rate JPEG companion. Ignore it while
        // H.264 decodes; it is only the fallback for lossy paths.
        if (!h264DecodeBroken_ && lastH264FrameMs_ > 0 && now - lastH264FrameMs_ < 1500) return;
        if (!image.loadFromData(payload, "JPG")) return;
    }

    // Keep the native image: ScreenStage scales while painting, so full screen
    // and window resizes never resample an already-shrunk frame.
    streamViewer_->setFrame(image);
    pushViewerFrame();
    writeRecordingFrame(image);
}

void MainWindow::startVideoDecodeWorker() {
    videoDecodeThread_ = std::thread([this] {
        [[maybe_unused]] const ComThreadScope com;
        std::unique_ptr<vibez::video::H264Decoder> decoder;
        // After a lost frame, a stream switch or a queue overflow the reference
        // chain is broken; decoding dependent frames would only paint garbage
        // and delay the recovery. Stay idle until the sender's keyframe.
        bool awaitingKeyframe = false;
        quint32 decodeSender = 0;
        while (true) {
            VideoDecodeJob job;
            {
                std::unique_lock lock(videoDecodeMutex_);
                videoDecodeReady_.wait(lock, [this] { return videoDecodeStopping_ || !videoDecodeQueue_.empty(); });
                if (videoDecodeStopping_) return;
                job = std::move(videoDecodeQueue_.front());
                videoDecodeQueue_.pop_front();
            }
            if (job.reset) {
                if (decoder) decoder->Reset();
                awaitingKeyframe = true;
                continue;
            }

            QImage image;
            bool failed = false;
            if (job.codec == static_cast<int>(vibez::client::VideoCodec::H264)) {
                if (job.senderId != decodeSender) {
                    decodeSender = job.senderId;
                    if (decoder) decoder->Reset();
                    awaitingKeyframe = true;
                }
                if (job.discontinuity) awaitingKeyframe = true;
                // A non-keyframe cannot rebuild a broken chain; dropping it keeps
                // the viewer on the last good picture instead of a glitch and
                // saves the decode work until the IDR arrives.
                if (awaitingKeyframe && !job.keyframe) continue;

                if (!decoder) decoder = std::make_unique<vibez::video::H264Decoder>();
                if (job.width > 0 && job.height > 0) decoder->SetStreamSize(job.width, job.height);
                vibez::video::DecodedFrame decoded;
                const auto status = decoder->DecodeFrame(
                    reinterpret_cast<const std::uint8_t*>(job.payload.constData()),
                    static_cast<std::size_t>(job.payload.size()), decoded);
                if (status == vibez::video::H264Decoder::DecodeStatus::Failed) {
                    failed = true;
                    awaitingKeyframe = true;
                    decoder->Reset();
                } else if (status == vibez::video::H264Decoder::DecodeStatus::Frame) {
                    awaitingKeyframe = false;
                    image = ImageFromBgra(std::move(decoded.bgra), decoded.width, decoded.height);
                    failed = image.isNull();
                }
                // Pending: the decoder accepted the packet but still owes a
                // picture. Not a failure; keep waiting for its output.
            } else if (!image.loadFromData(job.payload, "JPG")) {
                failed = true;
            }

            // Pending frames have no picture yet; skip the UI hop instead of
            // queueing a no-op that would cost a round trip through the event
            // loop.
            if (image.isNull() && !failed) continue;

            QMetaObject::invokeMethod(this, [this, senderId = job.senderId, image = std::move(image),
                                             codec = job.codec, keyframe = job.keyframe, failed]() mutable {
                onDecodedVideoFrame(senderId, std::move(image), codec, keyframe, failed);
            }, Qt::QueuedConnection);
        }
    });
}

void MainWindow::stopVideoDecodeWorker() {
    {
        std::lock_guard lock(videoDecodeMutex_);
        videoDecodeStopping_ = true;
        videoDecodeQueue_.clear();
    }
    videoDecodeReady_.notify_all();
    if (videoDecodeThread_.joinable()) videoDecodeThread_.join();
}

void MainWindow::resetVideoDecodeWorker() {
    std::lock_guard lock(videoDecodeMutex_);
    videoDecodeQueue_.clear();
    VideoDecodeJob reset;
    reset.reset = true;
    videoDecodeQueue_.push_back(std::move(reset));
    videoDecodeReady_.notify_one();
}

void MainWindow::requestKeyframeThrottled(const quint32 senderId) {
    // Recovery after loss needs an IDR, but a damaged stream drops many frames
    // in a row. Without this gate the viewer would ask for a keyframe on every
    // frame and make the congestion worse.
    constexpr qint64 kMinIntervalMs = 1000;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (lastKeyframeRequestMs_ > 0 && now - lastKeyframeRequestMs_ < kMinIntervalMs) return;
    lastKeyframeRequestMs_ = now;
    controller_->requestKeyframe(senderId);
}

void MainWindow::onDecodedVideoFrame(const quint32 senderId, QImage image, const int codec,
                                    const bool /*keyframe*/, const bool failed) {
    if (!streamViewer_ || senderId == 0 || senderId != viewingUserId_) return;
    const bool h264 = codec == static_cast<int>(vibez::client::VideoCodec::H264);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (failed && h264) {
        lastH264FrameMs_ = 0;
        requestKeyframeThrottled(senderId);
        return;
    }
    if (failed) return;
    if (image.isNull()) return; // The decoder consumed a packet but has no display frame yet.
    if (h264) {
        lastH264FrameMs_ = now;
    } else if (!h264DecodeBroken_ && lastH264FrameMs_ > 0 && now - lastH264FrameMs_ < 1500) {
        return;
    }
    streamViewer_->setFrame(image);
    pushViewerFrame();
    writeRecordingFrame(image);
}

void MainWindow::toggleRecording(const bool active) {
    if (!active) {
        stopRecording(QString());
        return;
    }
    if (!streamViewer_ || !streamViewer_->hasFrame()) {
        if (streamViewer_) streamViewer_->setRecordingActive(false);
        return;
    }
    const QImage source = streamViewer_->stage()->frame();
    if (source.isNull()) {
        streamViewer_->setRecordingActive(false);
        return;
    }
    // H.264 needs even dimensions; the odd row/column is invisible.
    const int width = source.width() & ~1;
    const int height = source.height() & ~1;
    if (width < 16 || height < 16) {
        appendLog(QStringLiteral("A transmissão é pequena demais para gravar."));
        streamViewer_->setRecordingActive(false);
        return;
    }

    QString directory = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
    if (directory.isEmpty()) directory = QDir::homePath();
    QDir().mkpath(directory);
    const QString suggested = QDir(directory).filePath(
        QStringLiteral("VibeZ-%1.mp4").arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"))));
    QString path = QFileDialog::getSaveFileName(this, QStringLiteral("Salvar gravação"), suggested,
                                                QStringLiteral("Vídeo MP4 (*.mp4)"));
    if (path.isEmpty()) {
        streamViewer_->setRecordingActive(false);
        return;
    }
    if (!path.endsWith(QStringLiteral(".mp4"), Qt::CaseInsensitive)) path += QStringLiteral(".mp4");

    auto recorder = std::make_unique<vibez::video::VideoRecorder>();
    std::string error;
    // The Sink Writer runs on a fixed 30 fps clock; the viewer renders whatever
    // the sender produces, which is close enough for a local recording.
    if (!recorder->Start(path.toStdWString(), width, height, 30, 8000000, error)) {
        appendLog(QStringLiteral("Não foi possível gravar: %1").arg(QString::fromStdString(error)));
        streamViewer_->setRecordingActive(false);
        return;
    }
    recorder_ = std::move(recorder);
    recordingStartMs_ = QDateTime::currentMSecsSinceEpoch();
    recordingPath_ = path;
    streamViewer_->setRecordingActive(true);
    appendLog(QStringLiteral("Gravando a transmissão em %1 (MP4, H.264).")
                  .arg(QDir::toNativeSeparators(path)));
}

void MainWindow::writeRecordingFrame(const QImage& image) {
    if (!recorder_ || !recorder_->Active() || image.isNull()) return;
    if (image.width() < recorder_->width() || image.height() < recorder_->height() ||
        image.width() > recorder_->width() + 2 || image.height() > recorder_->height() + 2) {
        stopRecording(QStringLiteral("a resolução da transmissão mudou"));
        return;
    }
    QImage frame = image;
    if (frame.width() != recorder_->width() || frame.height() != recorder_->height()) {
        frame = frame.copy(0, 0, recorder_->width(), recorder_->height());
    }
    if (frame.format() != QImage::Format_ARGB32 && frame.format() != QImage::Format_RGB32) {
        frame = frame.convertToFormat(QImage::Format_ARGB32);
    }
    const qint64 elapsed = QDateTime::currentMSecsSinceEpoch() - recordingStartMs_;
    if (!recorder_->WriteFrame(frame.constBits(), frame.bytesPerLine(), elapsed)) {
        const QString error = QString::fromStdString(recorder_->LastError());
        stopRecording(QStringLiteral("falha ao gravar o quadro: %1").arg(error));
    }
}

void MainWindow::stopRecording(const QString& reason) {
    const QString path = recordingPath_;
    recordingPath_.clear();
    recordingStartMs_ = 0;
    if (recorder_) {
        const bool wasActive = recorder_->Active();
        recorder_->Stop();
        recorder_.reset();
        if (wasActive && !path.isEmpty()) {
            if (reason.isEmpty()) {
                appendLog(QStringLiteral("Gravação salva em %1.").arg(QDir::toNativeSeparators(path)));
            } else {
                appendLog(QStringLiteral("Gravação encerrada (%1): %2.")
                              .arg(reason, QDir::toNativeSeparators(path)));
            }
        }
    }
    if (streamViewer_) streamViewer_->setRecordingActive(false);
}

void MainWindow::openStreamViewer(const quint32 userId) {
    if (userId == 0 || userId == controller_->sessionId()) return;

    if (streamViewer_ && viewingUserId_ != userId) {
        stopRecording(QStringLiteral("outra transmissão foi aberta"));
    }

    const auto& users = controller_->users();
    const auto found = std::find_if(users.begin(), users.end(),
                                    [userId](const auto& user) { return user.id == userId; });
    if (found == users.end() || !found->sharing) {
        appendLog(QStringLiteral("Esse participante não está compartilhando a tela."));
        return;
    }
    const QString name = QString::fromStdString(found->name);

    if (streamViewer_ && viewingUserId_ == userId) {
        streamViewer_->present();
        return;
    }

    const bool switching = streamViewer_ != nullptr;
    if (!streamViewer_) {
        streamViewer_ = new vibez::ui::ScreenViewer(this);
        connect(streamViewer_, &vibez::ui::ScreenViewer::dismissed, this, &MainWindow::closeStreamViewer);
        connect(streamViewer_, &vibez::ui::ScreenViewer::sharerSelected, this, &MainWindow::openStreamViewer);
        connect(streamViewer_, &vibez::ui::ScreenViewer::screenVolumeChanged, this,
                [this](const quint32 id, const int percent) {
                    if (id == 0) return;
                    userScreenVolumes_.insert(id, percent);
                    controller_->setUserScreenVolume(id, static_cast<float>(percent) / 100.0F);
                    rememberUserAudio(id);
                });
        connect(streamViewer_, &vibez::ui::ScreenViewer::volumeCommitted, this, [this] { settings_.Save(); });
        connect(streamViewer_, &vibez::ui::ScreenViewer::keyframeRequested, this, [this](const quint32 id) {
            if (id == 0) return;
            if (controller_->requestKeyframe(id)) appendLog(QStringLiteral("Keyframe solicitado a #%1.").arg(id));
            else appendLog(QStringLiteral("Não foi possível pedir o keyframe."));
        });
        connect(streamViewer_, &vibez::ui::ScreenViewer::modeChanged, this,
                [this](const vibez::ui::ScreenStage::Mode mode) { setStageMode(mode); });
        connect(streamViewer_, &vibez::ui::ScreenViewer::fullScreenRequested, this,
                &MainWindow::toggleStageFullScreen);
        connect(streamViewer_, &vibez::ui::ScreenViewer::pipRequested, this, &MainWindow::toggleStagePip);
        connect(streamViewer_, &vibez::ui::ScreenViewer::recordToggled, this,
                &MainWindow::toggleRecording);
    }

    viewingUserId_ = userId;
    h264DecodeBroken_ = false;
    lastH264FrameMs_ = 0;
    lastKeyframeRequestMs_ = 0;
    resetVideoDecodeWorker();
    streamViewer_->setSharers(SharingParticipants(users, controller_->sessionId()), userId);
    streamViewer_->setActive(userId, name);
    streamViewer_->setScreenVolume(userScreenVolumes_.value(userId, 100));
    streamViewer_->setMode(stageMode_);
    const QString waiting = switching ? QStringLiteral("Trocando de transmissão…")
                                      : QStringLiteral("Aguardando o primeiro quadro da transmissão…");
    streamViewer_->clearFrame(waiting);
    // The mirrored windows belong to the previous stream; never leave a stale
    // frame there while the new keyframe is on its way.
    if (stageFullScreen_) stageFullScreen_->stage()->clearFrame(waiting);
    if (stagePip_) stagePip_->stage()->clearFrame(waiting);
    streamViewer_->present();

    // A viewer that just opened has no decoder state; ask for a full frame now.
    if (!controller_->requestKeyframe(userId)) {
        appendLog(QStringLiteral("Não foi possível pedir o keyframe a %1.").arg(name));
    }
    refreshShareBanner();
    refreshMemberList();
}

void MainWindow::closeStreamViewer() {
    stopRecording(QString());
    if (streamViewer_) {
        vibez::ui::ScreenViewer* viewer = streamViewer_;
        streamViewer_ = nullptr;
        // The window may be closing because of its own closeEvent; disconnect
        // first so hiding and deleting it cannot re-enter this method.
        disconnect(viewer, nullptr, this, nullptr);
        viewer->hide();
        viewer->deleteLater();
    }
    viewingUserId_ = 0;
    closeStageWindows();
    refreshShareBanner();
    refreshMemberList();
}

void MainWindow::refreshShareBanner() {
    if (!shareBanner_ || !shareBannerCombo_) return;

    const auto sharers = SharingParticipants(controller_->users(), controller_->sessionId());
    if (streamViewer_) {
        streamViewer_->setSharers(sharers, viewingUserId_);
        shareBanner_->setVisible(false);
        return;
    }
    if (sharers.isEmpty()) {
        shareBanner_->setVisible(false);
        shareBannerCombo_->clear();
        return;
    }

    if (sharers.size() == 1) {
        shareBannerLabel_->setText(QStringLiteral("%1 está compartilhando a tela.").arg(sharers.front().name));
    } else {
        shareBannerLabel_->setText(QStringLiteral("%1 e mais %2 estão compartilhando a tela.")
                                       .arg(sharers.front().name)
                                       .arg(sharers.size() - 1));
    }

    const quint32 previous = shareBannerCombo_->currentData().toUInt();
    {
        const QSignalBlocker blocker(shareBannerCombo_);
        shareBannerCombo_->clear();
        for (const auto& sharer : sharers) {
            shareBannerCombo_->addItem(sharer.name, sharer.id);
        }
        int index = shareBannerCombo_->findData(previous);
        if (index < 0) index = 0;
        shareBannerCombo_->setCurrentIndex(index);
    }
    shareBannerCombo_->setVisible(sharers.size() > 1);
    shareBanner_->setVisible(true);
}

void MainWindow::setStageMode(const vibez::ui::ScreenStage::Mode mode, const bool remember) {
    stageMode_ = mode;
    if (streamViewer_) streamViewer_->setMode(mode);
    if (stageFullScreen_) stageFullScreen_->stage()->setMode(mode);
    if (stagePip_) stagePip_->stage()->setMode(mode);
    if (remember) {
        const QString name = StageModeName(mode);
        if (settings_.stage.mode != name) {
            settings_.stage.mode = name;
            settings_.Save();
        }
    }
}

void MainWindow::toggleStageFullScreen() {
    if (!streamViewer_) {
        appendLog(QStringLiteral("Abra a transmissão de um participante primeiro."));
        return;
    }
    if (stageFullScreen_) {
        // Toggling from the button closes; Esc/F11 inside the window also close.
        stageFullScreen_->close();
        return;
    }
    if (!streamViewer_->hasFrame()) {
        appendLog(QStringLiteral("Ainda não chegou nenhum quadro da transmissão."));
        return;
    }

    // PiP and full screen are mutually exclusive to avoid two copies of the
    // same stream fighting for attention.
    if (stagePip_) stagePip_->close();

    auto* window = new vibez::ui::StageWindow(vibez::ui::StageWindow::Role::FullScreen, this);
    stageFullScreen_ = window;
    window->stage()->setMode(streamViewer_->mode());
    window->stage()->setFrame(streamViewer_->stage()->frame());
    connect(window, &vibez::ui::StageWindow::dismissed, this, [this, window] {
        if (stageFullScreen_ == window) stageFullScreen_ = nullptr;
        window->deleteLater();
        if (streamViewer_) streamViewer_->setFullScreenActive(false);
    });
    window->present();
    streamViewer_->setFullScreenActive(true);
}

void MainWindow::toggleStagePip() {
    if (!streamViewer_) {
        appendLog(QStringLiteral("Abra a transmissão de um participante primeiro."));
        return;
    }
    if (stagePip_) {
        stagePip_->close();
        return;
    }
    if (!streamViewer_->hasFrame()) {
        appendLog(QStringLiteral("Ainda não chegou nenhum quadro da transmissão."));
        return;
    }
    if (stageFullScreen_) stageFullScreen_->close();

    auto* window = new vibez::ui::StageWindow(vibez::ui::StageWindow::Role::Pip, this);
    stagePip_ = window;
    window->stage()->setMode(streamViewer_->mode());
    window->stage()->setFrame(streamViewer_->stage()->frame());
    connect(window, &vibez::ui::StageWindow::dismissed, this, [this, window] {
        if (stagePip_ == window) stagePip_ = nullptr;
        window->deleteLater();
        if (streamViewer_) streamViewer_->setPipActive(false);
    });
    window->present();
    streamViewer_->setPipActive(true);
}

void MainWindow::closeStageWindows() {
    const auto closeWindow = [](vibez::ui::StageWindow*& member) {
        if (!member) return;
        vibez::ui::StageWindow* window = member;
        member = nullptr;
        // close() runs closeEvent synchronously, which emits dismissed; deleting
        // later avoids destroying the widget from inside its own handler.
        window->close();
        window->deleteLater();
    };
    closeWindow(stageFullScreen_);
    closeWindow(stagePip_);
}

void MainWindow::pushViewerFrame() {
    if (!streamViewer_ || !streamViewer_->hasFrame()) return;
    const QImage& image = streamViewer_->stage()->frame();
    if (stageFullScreen_) stageFullScreen_->stage()->setFrame(image);
    if (stagePip_) stagePip_->stage()->setFrame(image);
}

void MainWindow::restartAudio() {
    if (!controller_->isRunning()) {
        appendLog(QStringLiteral("Conecte-se antes de reiniciar o áudio."));
        return;
    }
    QString error;
    if (controller_->restartAudio(error)) {
        appendLog(QStringLiteral("Áudio reiniciado."));
    } else {
        appendLog(QStringLiteral("Falha ao reiniciar o áudio: ") + error);
    }
    updateAudioLabel();
}

void MainWindow::openSettings() {
    vibez::ui::SettingsDialog dialog(settings_, controller_->isRunning(), this);
    bool reconnect = false;
    bool installUpdate = false;
    connect(&dialog, &vibez::ui::SettingsDialog::reconnectRequested, this, [&reconnect] { reconnect = true; });
    connect(&dialog, &vibez::ui::SettingsDialog::appearancePreviewChanged, this,
            [this](const vibez::ui::AppearanceSettings& appearance) {
                applyAppearance(appearance);
            });
    connect(&dialog, &vibez::ui::SettingsDialog::checkForUpdatesRequested, this,
            [this] { startUpdateCheck(true); });
    connect(&dialog, &vibez::ui::SettingsDialog::installUpdateRequested, this,
            [&installUpdate] { installUpdate = true; });

    if (updateService_) {
        // While the modal dialog is open the service keeps running, so its
        // results are mirrored into the page instead of a second message box.
        connect(updateService_, &vibez::update::UpdateService::updateAvailable, &dialog,
                [&dialog](const QString& version, const QString& notes) {
                    dialog.setUpdateAvailable(version, notes);
                });
        connect(updateService_, &vibez::update::UpdateService::upToDate, &dialog,
                [&dialog](const QString& version) {
                    dialog.clearUpdateAvailable();
                    dialog.setUpdateStatus(
                        QStringLiteral("Você já está na versão mais recente (%1).").arg(version), false);
                });
        connect(updateService_, &vibez::update::UpdateService::failed, &dialog,
                [&dialog](const QString& message) {
                    dialog.clearUpdateAvailable();
                    dialog.setUpdateStatus(QStringLiteral("Falha ao verificar: ") + message, false);
                });
        // When the download completes while the dialog is open, leave the
        // restart confirmation for the main window and turn the page's button
        // into the install entry point instead of stacking two modals.
        connect(updateService_, &vibez::update::UpdateService::readyToInstall, &dialog,
                [&dialog](const QString&, const QString& version) {
                    dialog.setUpdateAvailable(version, QString());
                    dialog.setUpdateStatus(
                        QStringLiteral("A atualização %1 foi baixada e conferida.").arg(version), false);
                });
        connect(updateService_, &vibez::update::UpdateService::stateChanged, &dialog,
                [&dialog](const vibez::update::UpdateState state) {
                    if (state == vibez::update::UpdateState::Checking) {
                        dialog.setUpdateStatus(QStringLiteral("Consultando atualizações…"), true);
                    } else if (state == vibez::update::UpdateState::Downloading) {
                        dialog.setUpdateStatus(QStringLiteral("Baixando a atualização…"), true);
                    }
                });
        seedSettingsUpdateState(dialog);
    }

    updateDialogOpen_ = true;
    const int dialogResult = dialog.exec();
    updateDialogOpen_ = false;
    if (dialogResult != QDialog::Accepted) {
        applyAppearance(settings_.appearance);
        return;
    }

    const vibez::ui::AppSettings previous = settings_;
    settings_ = dialog.settings();
    // A check that finished while the dialog was open already advanced the
    // timestamp in the window's copy; keep the newer value for the daily limit.
    settings_.updates.lastCheckUtc =
        std::max(settings_.updates.lastCheckUtc, previous.updates.lastCheckUtc);
    settings_.windowGeometry = saveGeometry();
    settings_.Save();
    applySettings(previous);

    if (reconnect && controller_->isRunning()) {
        appendLog(QStringLiteral("Reconectando para aplicar o novo apelido…"));
        connectToServer();
    }

    if (installUpdate && updateService_) {
        using vibez::update::UpdateState;
        if (updateService_->state() == UpdateState::Available) {
            updateCheckUserInitiated_ = true;
            updateProgress_ = -1;
            updateService_->downloadUpdate();
        } else if (updateService_->state() == UpdateState::Ready) {
            promptInstallDownloadedUpdate();
        } else {
            startUpdateCheck(true);
        }
    }
}

void MainWindow::showNetworkStats() {
    if (!controller_) return;

    auto* dialog = new QDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(QStringLiteral("Estatísticas de rede"));
    dialog->setMinimumWidth(460);

    auto* layout = new QVBoxLayout(dialog);
    layout->setContentsMargins(18, 16, 18, 12);
    layout->setSpacing(10);

    auto* tcpBox = new QCheckBox(QStringLiteral("Forçar mídia por TCP (use quando um firewall bloqueia UDP)"));
    tcpBox->setChecked(controller_->forceTcpMedia());
    layout->addWidget(tcpBox);
    connect(tcpBox, &QCheckBox::toggled, this, [this](const bool on) {
        controller_->setForceTcpMedia(on);
        settings_.network.forceTcpMedia = on;
        settings_.Save();
    });

    auto* text = new QLabel;
    text->setTextFormat(Qt::RichText);
    text->setTextInteractionFlags(Qt::TextSelectableByMouse);
    text->setWordWrap(true);
    text->setMinimumHeight(320);
    text->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    layout->addWidget(text, 1);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);

    auto refresh = [this, text] {
        const auto summary = controller_->networkSummary();
        const auto color = [](const double value, const double warn, const double bad) {
            return value >= bad ? vibez::ui::theme::kRed
                                : (value >= warn ? vibez::ui::theme::kYellow : vibez::ui::theme::kGreen);
        };
        const auto formatRate = [](const double bitsPerSecond) {
            if (bitsPerSecond >= 1.0e6) return QString::number(bitsPerSecond / 1.0e6, 'f', 2) + QStringLiteral(" Mbps");
            return QString::number(bitsPerSecond / 1.0e3, 'f', 0) + QStringLiteral(" kbps");
        };
        const auto formatBytes = [](const quint64 bytes) {
            if (bytes >= 1024ULL * 1024ULL) return QString::number(static_cast<double>(bytes) / (1024.0 * 1024.0), 'f', 1) + QStringLiteral(" MB");
            if (bytes >= 1024ULL) return QString::number(static_cast<double>(bytes) / 1024.0, 'f', 1) + QStringLiteral(" KB");
            return QString::number(bytes) + QStringLiteral(" B");
        };

        QString html;
        html += QStringLiteral("<div style='line-height:150%'>");
        html += QStringLiteral("<b>Transporte:</b> %1 &nbsp;·&nbsp; <b>Protocolo:</b> v%2<br>")
                    .arg(summary.tcpMedia ? QStringLiteral("TCP (fallback)")
                                          : (summary.udpVerified ? QStringLiteral("UDP") : QStringLiteral("UDP (não verificado)")))
                    .arg(summary.protocolVersion);
        const QString rtt = summary.serverRttMs >= 0.0
                                ? QStringLiteral("%1 ms").arg(std::lround(summary.serverRttMs))
                                : QStringLiteral("—");
        html += QStringLiteral("<b>Ping servidor:</b> <span style='color:%1'>%2</span><br>")
                    .arg(color(summary.serverRttMs < 0.0 ? 0.0 : summary.serverRttMs, 80.0, 180.0), rtt);
        html += QStringLiteral("<b>Perda de saída:</b> <span style='color:%1'>%2%</span><br>")
                    .arg(color(summary.outboundLoss * 100.0, 1.0, 5.0),
                         QString::number(summary.outboundLoss * 100.0, 'f', 1));
        html += QStringLiteral("<b>Enviado:</b> %1 &nbsp;·&nbsp; <b>Recebido:</b> %2<br>")
                    .arg(formatBytes(summary.bytesSent), formatBytes(summary.bytesReceived));
        html += QStringLiteral("<b>NACKs enviados:</b> %1 &nbsp;·&nbsp; <b>Reenvios:</b> %2 &nbsp;·&nbsp; "
                               "<b>Keyframes pedidos:</b> %3<br>")
                    .arg(summary.nacksSent)
                    .arg(summary.retransmits)
                    .arg(summary.keyframeRequests);

        const auto& media = summary.media;
        html += QStringLiteral("<b>Vídeo enviado:</b> %1 fps &nbsp;·&nbsp; %2<br>")
                    .arg(QString::number(media.sendFps, 'f', 1), formatRate(media.sendBytesPerSecond * 8.0));
        html += QStringLiteral("<b>Vídeo recebido:</b> %1 fps &nbsp;·&nbsp; <b>Bitrate alvo:</b> %2<br>")
                    .arg(QString::number(media.receiveFps, 'f', 1), formatRate(media.targetBitrateBps));
        html += QStringLiteral("<span style='color:%1'>Descartados na remontagem: %2</span><br>")
                    .arg(media.framesDropped > 0 ? vibez::ui::theme::kYellow : vibez::ui::theme::kMutedDim)
                    .arg(media.framesDropped);
        const QString queueColor = summary.outboundDroppedMessages > 0 ? vibez::ui::theme::kYellow
                                                                       : vibez::ui::theme::kMutedDim;
        html += QStringLiteral("<b>Fila TCP:</b> %1 em %2 mensagens &nbsp;·&nbsp; "
                               "<span style='color:%3'>descartados: %4 (%5)</span><br>")
                    .arg(formatBytes(summary.outboundQueueBytes))
                    .arg(summary.outboundQueueMessages)
                    .arg(queueColor, QString::number(summary.outboundDroppedMessages),
                         formatBytes(summary.outboundDroppedBytes));
        html += QStringLiteral("<span style='color:%1'>Quadros: %2 enviados · %3 recebidos</span><br>")
                    .arg(vibez::ui::theme::kMutedDim)
                    .arg(media.framesSent)
                    .arg(media.framesReceived);

        html += QStringLiteral("<hr><b>Participantes</b><br>");
        if (summary.peers.empty()) {
            html += QStringLiteral("<span style='color:%1'>Nenhum dado de qualidade ainda.</span>")
                        .arg(vibez::ui::theme::kMutedDim);
        } else {
            for (const auto& peer : summary.peers) {
                const QString name = [this, &peer] {
                    const auto& users = controller_->users();
                    const auto found = std::find_if(users.begin(), users.end(),
                                                    [&peer](const auto& user) { return user.id == peer.userId; });
                    return found == users.end() ? QStringLiteral("#%1").arg(peer.userId)
                                                : QString::fromStdString(found->name);
                }();
                QString details;
                if (peer.rttMs >= 0.0) details += QStringLiteral("ping %1 ms").arg(std::lround(peer.rttMs));
                if (peer.lossFraction > 0.0005) {
                    if (!details.isEmpty()) details += QStringLiteral(" · ");
                    details += QStringLiteral("perda %1%").arg(QString::number(peer.lossFraction * 100.0, 'f', 1));
                }
                if (peer.jitterMs > 0.5) {
                    if (!details.isEmpty()) details += QStringLiteral(" · ");
                    details += QStringLiteral("jitter %1 ms").arg(std::lround(peer.jitterMs));
                }
                if (peer.bitrateBps > 1.0) {
                    if (!details.isEmpty()) details += QStringLiteral(" · ");
                    details += formatRate(peer.bitrateBps);
                }
                if (details.isEmpty()) details = QStringLiteral("sem dados");
                html += QStringLiteral("%1 — <span style='color:%2'>%3</span><br>")
                            .arg(name.toHtmlEscaped(),
                                 color(peer.lossFraction * 100.0, 1.0, 5.0), details);
            }
        }
        html += QStringLiteral("</div>");
        text->setText(html);
    };

    auto* timer = new QTimer(dialog);
    connect(timer, &QTimer::timeout, dialog, refresh);
    timer->start(1000);
    refresh();
    dialog->open();
}

void MainWindow::applyAppearance(const vibez::ui::AppearanceSettings& appearance) {
    vibez::ui::theme::apply(*qApp, appearance);
    const QIcon appIcon(vibez::ui::icons::appIcon(256));
    QApplication::setWindowIcon(appIcon);
    setWindowIcon(appIcon);
    if (tray_) tray_->refreshIcon();
    rebuildChatView();
    refreshMemberList();
    refreshUserPanel();
}

void MainWindow::applySettings(const vibez::ui::AppSettings& previous) {
    Q_UNUSED(previous);
    applyAppearance(settings_.appearance);

    // The login page mirrors the saved preferences; CLI arguments still win
    // once, because main() only overrides them when given explicitly.
    hostEdit_->setText(settings_.identity.host);
    portSpin_->setValue(settings_.identity.port);
    nicknameEdit_->setText(settings_.identity.nickname);

    controller_->setAudioDevices(settings_.audio.captureDeviceId, settings_.audio.playbackDeviceId);
    controller_->setMicrophoneGain(settings_.audio.microphoneGain);
    controller_->setMasterVolume(static_cast<float>(settings_.audio.masterVolume) / 100.0F);
    controller_->setAudioProcessing(ToAudioProcessing(settings_.audio));
    if (controller_->isRunning()) {
        QString error;
        const bool applied = controller_->applyAudioDevices(settings_.audio.captureDeviceId,
                                                            settings_.audio.playbackDeviceId, error);
        if (!applied) {
            appendLog(QStringLiteral("Não foi possível usar os dispositivos escolhidos: ") + error);
        } else if (!error.isEmpty()) {
            appendLog(QStringLiteral("Áudio com aviso: ") + error);
        } else {
            appendLog(QStringLiteral("Dispositivos de áudio atualizados: ") + audioDeviceSummary());
        }
    }

    shareFps_ = settings_.video.fps;
    shareJpegQuality_ = settings_.video.jpegQuality;
    shareMaxWidth_ = settings_.video.maxWidth;
    shareBitrateMbps_ = settings_.video.bitrateMbps;
    shareSystemAudio_ = settings_.audio.shareSystemAudio;
    controller_->setVideoBitrate(static_cast<double>(settings_.video.bitrateMbps) * 1000000.0);
    controller_->setForceTcpMedia(settings_.network.forceTcpMedia);
    if (shareTimer_->isActive()) shareTimer_->setInterval(std::max(1, 1000 / std::max(1, shareFps_)));

    applyPushToTalkSettings();
    updateAudioLabel();
    refreshUserPanel();
    refreshMemberList();
    updateStatusBar();
}

void MainWindow::applyPushToTalkSettings() {
    unregisterPushToTalkHotkey();
    pushToTalkHeld_ = false;
    pushToTalkEnabled_ = settings_.pushToTalk.enabled;

    if (pushToTalkEnabled_ && !registerPushToTalkHotkey(settings_.pushToTalk.shortcut)) {
        pushToTalkEnabled_ = false;
        settings_.pushToTalk.enabled = false;
        appendLog(QStringLiteral("O atalho de push-to-talk (%1) não pôde ser registrado; ele pode estar em uso por "
                                 "outro aplicativo. Escolha outro em Configurações.")
                      .arg(settings_.pushToTalk.shortcut));
    }

    if (controller_->isRunning()) controller_->setLocalMuted(pushToTalkEnabled_ || muted_);
    refreshMicButton();
}

bool MainWindow::registerPushToTalkHotkey(const QString& sequence) {
    if (sequence.isEmpty()) return false;
    const QKeySequence parsed(sequence, QKeySequence::PortableText);
    if (parsed.isEmpty()) return false;

    const QKeyCombination combination = parsed[0];
    const Qt::KeyboardModifiers modifiers = combination.keyboardModifiers();
    if (modifiers == Qt::NoModifier) return false;

    UINT winModifiers = MOD_NOREPEAT;
    if (modifiers & Qt::ControlModifier) winModifiers |= MOD_CONTROL;
    if (modifiers & Qt::AltModifier) winModifiers |= MOD_ALT;
    if (modifiers & Qt::ShiftModifier) winModifiers |= MOD_SHIFT;
    if (modifiers & Qt::MetaModifier) winModifiers |= MOD_WIN;

    const int key = combination.key();
    int virtualKey = 0;
    if (key >= Qt::Key_A && key <= Qt::Key_Z) virtualKey = 'A' + (key - Qt::Key_A);
    else if (key >= Qt::Key_0 && key <= Qt::Key_9) virtualKey = '0' + (key - Qt::Key_0);
    else if (key >= Qt::Key_F1 && key <= Qt::Key_F24) virtualKey = VK_F1 + (key - Qt::Key_F1);
    else if (key == Qt::Key_Space) virtualKey = VK_SPACE;
    else if (key == Qt::Key_Tab) virtualKey = VK_TAB;
    else if (key == Qt::Key_Insert) virtualKey = VK_INSERT;
    else if (key == Qt::Key_Home) virtualKey = VK_HOME;
    else if (key == Qt::Key_End) virtualKey = VK_END;
    else if (key == Qt::Key_PageUp) virtualKey = VK_PRIOR;
    else if (key == Qt::Key_PageDown) virtualKey = VK_NEXT;
    else return false;

    // Registered for the window so WM_HOTKEY reaches nativeEvent: messages with
    // a NULL window are posted to the thread queue and Qt does not route them to
    // nativeEvent.
    if (!RegisterHotKey(reinterpret_cast<HWND>(winId()), kPushToTalkHotkeyId, winModifiers,
                        static_cast<UINT>(virtualKey))) return false;
    pushToTalkVirtualKey_ = virtualKey;
    return true;
}

void MainWindow::unregisterPushToTalkHotkey() {
    if (pushToTalkVirtualKey_ == 0) return;
    UnregisterHotKey(reinterpret_cast<HWND>(winId()), kPushToTalkHotkeyId);
    pushToTalkVirtualKey_ = 0;
}

void MainWindow::setPushToTalkHeld(const bool held) {
    if (held == pushToTalkHeld_) return;
    pushToTalkHeld_ = held;
    if (held) pushToTalkTimer_->start();
    if (pushToTalkEnabled_ && controller_->isRunning()) {
        // The microphone button is a hard mute: while it is off push-to-talk
        // does not transmit, matching what the server was told.
        controller_->setLocalMuted(!(held && !muted_));
    }
    refreshMicButton();
}

void MainWindow::refreshMicButton() {
    if (!micButton_) return;
    syncTray();
    const bool enabled = !muted_;
    {
        const QSignalBlocker blocker(micButton_);
        micButton_->setChecked(enabled);
    }

    if (!enabled) {
        micButton_->setIcon(vibez::ui::icons::icon(vibez::ui::icons::Glyph::MicOff,
                                                   QColor(vibez::ui::theme::kRed), 16));
        micButton_->setToolTip(QStringLiteral("Microfone desativado — clique para voltar a transmitir."));
        return;
    }
    if (pushToTalkEnabled_) {
        const bool transmitting = pushToTalkHeld_;
        micButton_->setIcon(vibez::ui::icons::icon(transmitting ? vibez::ui::icons::Glyph::Broadcast
                                                                : vibez::ui::icons::Glyph::Mic,
                                                   QColor(transmitting ? vibez::ui::theme::kGreen
                                                                       : vibez::ui::theme::kMuted),
                                                   16));
        micButton_->setToolTip(QStringLiteral("Push-to-talk: segure %1 para falar.")
                                   .arg(settings_.pushToTalk.shortcut));
        return;
    }
    micButton_->setIcon(vibez::ui::icons::icon(vibez::ui::icons::Glyph::Mic,
                                               QColor(vibez::ui::theme::kGreen), 16));
    micButton_->setToolTip(QStringLiteral("Microfone ativo — clique para silenciar."));
}

void MainWindow::refreshDeafenButton() {
    if (!deafenButton_) return;
    {
        const QSignalBlocker blocker(deafenButton_);
        deafenButton_->setChecked(deafened_);
    }
    deafenButton_->setIcon(vibez::ui::icons::icon(
        deafened_ ? vibez::ui::icons::Glyph::HeadphonesOff : vibez::ui::icons::Glyph::Headphones,
        QColor(deafened_ ? vibez::ui::theme::kRed : vibez::ui::theme::kMuted), 16));
    deafenButton_->setToolTip(deafened_
                                  ? QStringLiteral("Áudio silenciado — clique (ou Ctrl+Shift+D) para ouvir de novo.")
                                  : QStringLiteral("Ensurdecer (Ctrl+Shift+D)"));
    syncTray();
}

void MainWindow::toggleDeafen(const bool deafened) {
    if (deafened == deafened_) return;
    deafened_ = deafened;

    if (deafened) {
        // Deafening implies muting the microphone, as in Discord: if the
        // microphone was live, remember it so undeafening restores it.
        deafenMutedMic_ = !muted_;
        if (deafenMutedMic_) toggleMicrophone(false);
    } else if (deafenMutedMic_) {
        deafenMutedMic_ = false;
        toggleMicrophone(true);
    }

    controller_->setDeafened(deafened_);
    refreshDeafenButton();
    appendLog(deafened_ ? QStringLiteral("Áudio silenciado (ensurdecido).")
                        : QStringLiteral("Áudio reativado."));
}

void MainWindow::registerGlobalHotkeys() {
    const UINT modifiers = MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT;
    const HWND window = reinterpret_cast<HWND>(winId());
    if (RegisterHotKey(window, kToggleMuteHotkeyId, modifiers, 'M')) {
        qInfo("VibeZ: atalho global Ctrl+Shift+M registrado.");
    } else {
        qWarning("VibeZ: Ctrl+Shift+M indisponivel; o atalho de mudo nao sera registrado.");
    }
    if (RegisterHotKey(window, kToggleDeafenHotkeyId, modifiers, 'D')) {
        qInfo("VibeZ: atalho global Ctrl+Shift+D registrado.");
    } else {
        qWarning("VibeZ: Ctrl+Shift+D indisponivel; o atalho de ensurdecer nao sera registrado.");
    }
}

void MainWindow::unregisterGlobalHotkeys() {
    const HWND window = reinterpret_cast<HWND>(winId());
    UnregisterHotKey(window, kToggleMuteHotkeyId);
    UnregisterHotKey(window, kToggleDeafenHotkeyId);
}

void MainWindow::refreshShareButtons() {
    if (!shareButton_) return;
    {
        const QSignalBlocker blocker(shareButton_);
        shareButton_->setChecked(sharing_);
    }
    shareButton_->setIcon(vibez::ui::icons::icon(vibez::ui::icons::Glyph::Monitor,
                                                 QColor(sharing_ ? vibez::ui::theme::kGreen
                                                                 : vibez::ui::theme::kMutedDim),
                                                 16));
    shareButton_->setToolTip(sharing_ ? QStringLiteral("Parar de compartilhar a tela")
                                      : QStringLiteral("Compartilhar a tela com o canal"));
}

void MainWindow::refreshUserPanel() {
    if (!userName_ || !userAvatar_ || !userTag_) return;
    QString nickname = settings_.identity.nickname;
    const quint32 selfId = controller_->sessionId();
    if (selfId != 0) {
        // The nickname that matters is the one the server knows about, which may
        // come from the command line instead of the saved settings.
        for (const auto& user : controller_->users()) {
            if (user.id == selfId) {
                nickname = QString::fromStdString(user.name);
                break;
            }
        }
    }
    if (nickname.isEmpty()) nickname = QStringLiteral("Convidado");
    userName_->setText(nickname);
    userAvatar_->setPixmap(vibez::ui::icons::avatar(nickname, 32));
    if (selfId != 0) {
        userTag_->setText(QStringLiteral("#%1").arg(selfId));
    } else {
        userTag_->setText(QStringLiteral("Desconectado"));
    }
    refreshMicButton();
}

QString MainWindow::audioDeviceSummary() const {
    const QString microphone = settings_.audio.captureDeviceId.isEmpty()
        ? QStringLiteral("padrão do Windows")
        : settings_.audio.captureDeviceName;
    const QString output = settings_.audio.playbackDeviceId.isEmpty()
        ? QStringLiteral("padrão do Windows")
        : settings_.audio.playbackDeviceName;
    return QStringLiteral("Mic: %1 • Saída: %2").arg(microphone, output);
}

bool MainWindow::nativeEvent(const QByteArray& eventType, void* message, qintptr* result) {
    if (eventType == QByteArrayLiteral("windows_generic_MSG") && message) {
        const auto* msg = static_cast<const MSG*>(message);
        if (msg->message == WM_HOTKEY) {
            const int id = static_cast<int>(msg->wParam);
            if (id == kPushToTalkHotkeyId) {
                setPushToTalkHeld(true);
                if (result) *result = 0;
                return true;
            }
            if (id == kToggleMuteHotkeyId) {
                // Deafen keeps the microphone muted; the button still lets the
                // user decide what happens when they undeafen.
                toggleMicrophone(muted_);
                if (result) *result = 0;
                return true;
            }
            if (id == kToggleDeafenHotkeyId) {
                toggleDeafen(!deafened_);
                if (result) *result = 0;
                return true;
            }
        }
    }
    return QMainWindow::nativeEvent(eventType, message, result);
}

void MainWindow::refreshMemberList() {
    if (!memberList_) return;

    const auto& users = controller_->users();
    const quint32 selfId = controller_->sessionId();
    std::vector<MemberView> members;
    members.reserve(users.size());
    for (const auto& user : users) {
        MemberView view;
        view.id = user.id;
        view.name = QString::fromStdString(user.name);
        view.channel = channelName(user.channel);
        view.isSelf = selfId != 0 && user.id == selfId;
        view.muted = user.muted;
        view.sharing = user.sharing;
        view.screenEnabled = user.sharing && !view.isSelf;
        view.mutedForMe = userPlaybackMuted_.contains(user.id);
        view.volume = userVolumes_.value(user.id, 100);
        view.screenVolume = userScreenVolumes_.value(user.id, 100);
        view.level = controller_->userLevel(user.id);
        members.push_back(view);
    }

    // Attach the network quality reported for each participant. Stats only
    // arrive from peers that advertise v5, so a missing entry simply renders
    // no dot instead of a misleading "poor" value.
    const auto summary = controller_->networkSummary();
    for (auto& view : members) {
        if (view.isSelf) continue;
        const auto peer = std::find_if(summary.peers.begin(), summary.peers.end(),
                                       [&view](const auto& entry) { return entry.userId == view.id; });
        if (peer == summary.peers.end()) continue;
        const double rtt = peer->rttMs;
        const double loss = peer->lossFraction * 100.0;
        const double jitter = peer->jitterMs;
        if (rtt < 0.0 && loss <= 0.0 && jitter <= 0.0) continue;
        if (loss >= 5.0 || rtt >= 250.0) {
            view.quality = 3;
        } else if (loss >= 1.0 || rtt >= 100.0 || jitter >= 40.0) {
            view.quality = 2;
        } else {
            view.quality = 1;
        }
        QStringList parts;
        if (rtt >= 0.0) parts << QStringLiteral("ping %1 ms").arg(std::lround(rtt));
        if (loss > 0.05) parts << QStringLiteral("perda %1%").arg(QString::number(loss, 'f', 1));
        if (jitter > 0.5) parts << QStringLiteral("jitter %1 ms").arg(std::lround(jitter));
        view.qualityText = parts.join(QStringLiteral(" · "));
    }

    memberList_->setMembers(members);
    if (memberCount_) memberCount_->setText(QString::number(members.size()));

    QString activeChannel = QStringLiteral("Sem canal");
    quint32 activeChannelId = 0;
    if (selfId != 0) {
        const auto self = std::find_if(users.begin(), users.end(),
                                       [selfId](const auto& user) { return user.id == selfId; });
        if (self != users.end() && self->channel != 0) {
            activeChannelId = self->channel;
            activeChannel = channelName(self->channel);
        }
    }
    // Entering a different channel swaps the conversation: load its local
    // history once instead of showing the previous channel's messages.
    if (activeChannelId != 0 && activeChannelId != chatHistoryChannel_) {
        reloadChatForChannel(activeChannelId);
    } else if (activeChannelId == 0 && !typingUsers_.isEmpty()) {
        typingUsers_.clear();
        typingUntilMs_.clear();
        refreshTypingIndicator();
    }
    if (currentChannel_) currentChannel_->setText(activeChannel);
    if (headerChannel_) headerChannel_->setText(activeChannel == QStringLiteral("Sem canal")
                                                    ? QStringLiteral("Nenhum canal")
                                                    : QStringLiteral("# ") + activeChannel);
    if (chatInput_) {
        chatInput_->setPlaceholderText(activeChannel == QStringLiteral("Sem canal")
                                           ? QStringLiteral("Entre em um canal para conversar")
                                           : QStringLiteral("Conversar em #%1").arg(activeChannel));
    }
    if (railBadge_) {
        railBadge_->setText(members.empty() ? QString() : QString::number(members.size()));
        railBadge_->setVisible(!members.empty());
    }

    if (voiceStatus_) {
        voiceStatus_->setText(controller_->isRunning() ? QStringLiteral("Voz conectada")
                                                       : QStringLiteral("Não conectado à voz"));
    }

    refreshShareButtons();
    refreshUserPanel();
    updateStatusBar();
}


void MainWindow::updateLevels() {
    if (!controller_->isRunning()) {
        localLevel_->setValue(0);
        return;
    }
    localLevel_->setValue(std::clamp(static_cast<int>(controller_->localLevel() * 100.0F), 0, 100));

    QHash<quint32, float> levels;
    for (const auto& user : controller_->users()) levels.insert(user.id, controller_->userLevel(user.id));
    if (memberList_) memberList_->setLevels(levels);

    updateStatusBar();
}

void MainWindow::updateAudioLabel() {
    if (!controller_->isRunning()) {
        audioLabel_->setText(QStringLiteral("Áudio: —"));
        connectAudio_->setText(QString());
        return;
    }
    const bool playing = controller_->playbackRunning();
    const bool recording = controller_->microphoneRunning();
    if (playing && recording) {
        const QString text = QStringLiteral("Áudio: ativo (48 kHz mono, Opus)");
        audioLabel_->setText(text);
        connectAudio_->setText(text);
        lastAudioError_.clear();
        return;
    }

    QString text;
    if (playing && !recording) {
        // The important case this UI must make obvious: the other side is
        // audible, but nobody hears you.
        text = QStringLiteral("Ouvindo, mas o microfone falhou: ") + controller_->microphoneError();
    } else if (!playing && recording) {
        text = QStringLiteral("Microfone ativo, mas a saída de áudio falhou: ") + controller_->audioError();
    } else {
        text = QStringLiteral("Áudio indisponível: ") + controller_->audioError();
    }
    audioLabel_->setText(text);
    connectAudio_->setText(text);
    if (text != lastAudioError_) {
        lastAudioError_ = text;
        appendLog(text);
    }
}

void MainWindow::updateStatusBar() {
    if (!statusPill_) return;
    const ConnectionState state = controller_->state();
    statusPill_->setText(StateText(state));
    const char* pillState = "bad";
    if (state == ConnectionState::Connected) pillState = "ok";
    else if (state == ConnectionState::Connecting || state == ConnectionState::Reconnecting) pillState = "warn";
    if (statusPill_->property("state").toString() != QLatin1String(pillState)) {
        statusPill_->setProperty("state", QString::fromLatin1(pillState));
        statusPill_->style()->unpolish(statusPill_);
        statusPill_->style()->polish(statusPill_);
        statusPill_->update();
    }

    QString details = StateText(state);
    if (controller_->sessionId() != 0) details += QStringLiteral(" • você é #%1").arg(controller_->sessionId());
    if (controller_->isRunning()) {
        details += QStringLiteral(" • ") + audioDeviceSummary();
        details += QStringLiteral(" • pacotes recebidos: %1").arg(controller_->receivedPackets());
    }
    statusPill_->setToolTip(details);
}

void MainWindow::showConnectPage() {
    pages_->setCurrentWidget(connectPage_);
    inRoom_ = false;
    connectButton_->setEnabled(true);
    connectButton_->setText(QStringLiteral("Conectar"));
    {
        const QSignalBlocker blocker(micButton_);
        micButton_->setChecked(true);
        muted_ = false;
    }
    // Leaving the call clears the local audio controls: deafen is a call-level
    // state, not a preference.
    deafened_ = false;
    deafenMutedMic_ = false;
    controller_->setDeafened(false);
    refreshMicButton();
    refreshDeafenButton();
    {
        const QSignalBlocker blocker(shareButton_);
        shareButton_->setChecked(false);
        sharing_ = false;
    }
    refreshShareButtons();
    if (shareTimer_) shareTimer_->stop();
    sharedScreen_ = nullptr;
    shareWidth_ = 0;
    shareHeight_ = 0;
    forceKeyframe_ = false;
    // The next connection must start without a channel to rejoin.
    currentChannelId_ = 0;

    // A new connection starts a new presence baseline: the first snapshot must
    // not be announced as a wave of "someone joined" notifications.
    presencePrimed_ = false;
    reconnectNotified_ = false;
    sessionSeen_ = false;
    knownUsers_.clear();
    syncTray();
}

void MainWindow::showRoomPage() {
    pages_->setCurrentWidget(roomPage_);
    inRoom_ = true;
    presencePrimed_ = false;
    knownUsers_.clear();
    refreshMicButton();
    refreshShareButtons();
    refreshUserPanel();
    refreshMemberList();
    setChatMode(false);
}

void MainWindow::clearRoom() {
    if (shareTimer_) shareTimer_->stop();
    screenCapture_.Stop();
    sharedScreen_ = nullptr;
    forceKeyframe_ = false;
    // Close any viewer and extra windows first: their refresh helpers read the
    // current presence, which is still valid here. The saved presentation is
    // kept so the next stream reopens with the same fit/fill/1:1 choice.
    closeStreamViewer();
    channelList_->clear();
    memberList_->setMembers({});
    memberCount_->setText(QStringLiteral("0"));
    chatView_->clear();
    chatInput_->clear();
    // The file stays on disk; only the on-screen conversation is cleared.
    chatEntries_.clear();
    chatHistoryChannel_ = 0;
    unreadChat_ = 0;
    typingUsers_.clear();
    typingUntilMs_.clear();
    if (typingTimer_) typingTimer_->stop();
    if (typingStatus_) typingStatus_->setVisible(false);
    lastTypingSentMs_ = 0;
    updateChatBadge();
    currentChannel_->setText(QStringLiteral("Sem canal"));
    headerChannel_->setText(QStringLiteral("Nenhum canal"));
    voiceStatus_->setText(QStringLiteral("Não conectado à voz"));
    localLevel_->setValue(0);
    if (shareBanner_) shareBanner_->setVisible(false);
    if (shareBannerCombo_) shareBannerCombo_->clear();
    setStageMode(StageModeFromName(settings_.stage.mode), false);
    userAudioApplied_.clear();
    setChatMode(false);
}

void MainWindow::appendLog(const QString& message) {
    logView_->appendPlainText(QStringLiteral("[%1] %2").arg(QTime::currentTime().toString(QStringLiteral("HH:mm:ss")), message));
}

QString MainWindow::channelName(const quint32 channelId) const {
    for (const auto& channel : controller_->channels()) {
        if (channel.id == channelId) return QString::fromStdString(channel.name);
    }
    return QStringLiteral("#%1").arg(channelId);
}

void MainWindow::setupUpdates() {
    updateService_ = new vibez::update::UpdateService(this);

    connect(updateService_, &vibez::update::UpdateService::stateChanged, this,
            [this](vibez::update::UpdateState) { refreshUpdateButton(); });

    connect(updateService_, &vibez::update::UpdateService::updateAvailable, this,
            [this](const QString& version, const QString& notes) {
                Q_UNUSED(notes);
                recordUpdateCheck();
                refreshUpdateButton();
                const QString message = QStringLiteral("A versão %1 do VibeZ está disponível.").arg(version);
                appendLog(message);
                statusBar()->showMessage(message, 8000);
                if (tray_) {
                    tray_->notify(QStringLiteral("Atualização do VibeZ"),
                                  message + QStringLiteral(" Use o botão na tela inicial para instalar."));
                }
            });

    connect(updateService_, &vibez::update::UpdateService::upToDate, this,
            [this](const QString& version) {
                recordUpdateCheck();
                refreshUpdateButton();
                const bool notify = updateCheckUserInitiated_;
                updateCheckUserInitiated_ = false;
                statusBar()->showMessage(QStringLiteral("VibeZ atualizado (versão %1).").arg(version), 5000);
                if (notify && !updateDialogOpen_) {
                    QMessageBox::information(this, QStringLiteral("Atualizações"),
                                             QStringLiteral("Você já está na versão mais recente (%1).")
                                                 .arg(version));
                }
            });

    connect(updateService_, &vibez::update::UpdateService::downloadProgress, this,
            [this](const qint64 received, const qint64 total) {
                updateProgress_ = total > 0 ? static_cast<int>(received * 100 / total) : -1;
                refreshUpdateButton();
            });

    connect(updateService_, &vibez::update::UpdateService::readyToInstall, this,
            [this](const QString& installerPath, const QString& version) {
                pendingInstallerPath_ = installerPath;
                updateCheckUserInitiated_ = false;
                updateProgress_ = -1;
                refreshUpdateButton();
                appendLog(QStringLiteral("Atualização %1 baixada e conferida.").arg(version));
                // Let the button repaint before the modal confirmation appears.
                // While the settings dialog is open it shows the install button
                // itself, so the prompt waits until that dialog is dismissed.
                if (!updateDialogOpen_) {
                    QTimer::singleShot(0, this, &MainWindow::promptInstallDownloadedUpdate);
                }
            });

    connect(updateService_, &vibez::update::UpdateService::failed, this,
            [this](const QString& message) {
                const bool notify = updateCheckUserInitiated_;
                updateCheckUserInitiated_ = false;
                updateProgress_ = -1;
                pendingInstallerPath_.clear();
                refreshUpdateButton();
                statusBar()->showMessage(QStringLiteral("Atualização: ") + message, 8000);
                appendLog(QStringLiteral("Atualização: ") + message);
                if (notify && !updateDialogOpen_) {
                    QMessageBox::warning(this, QStringLiteral("Atualizações"), message);
                } else {
                    qWarning("VibeZ: verificacao de atualizacoes falhou: %s", qPrintable(message));
                }
            });

    refreshUpdateButton();

    // Startup check at most once a day. The flag and timestamp live in the INI,
    // and a dev tree never contacts GitHub (the installer would replace nothing).
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    const qint64 elapsed = now - settings_.updates.lastCheckUtc;
    const bool due = settings_.updates.lastCheckUtc <= 0 || elapsed < 0 || elapsed >= 24 * 60 * 60;
    if (settings_.updates.checkOnStartup && due && vibez::update::IsInstalledBuild()) {
        QTimer::singleShot(8000, this, [this] { startUpdateCheck(false); });
    }
}

void MainWindow::startUpdateCheck(const bool userInitiated) {
    if (!updateService_ || updateService_->busy()) return;
    if (!vibez::update::IsInstalledBuild()) {
        if (userInitiated) {
            QMessageBox::information(
                this, QStringLiteral("Atualizações"),
                QStringLiteral("As atualizações automáticas só funcionam na versão instalada do VibeZ.\n\n"
                               "Baixe o instalador mais recente em "
                               "https://github.com/Miguel00Roza/VibeZ/releases."));
        }
        return;
    }
    updateCheckUserInitiated_ = userInitiated;
    updateProgress_ = -1;
    updateService_->checkForUpdates(userInitiated);
}

void MainWindow::handleUpdateButton() {
    if (!updateService_) return;
    using vibez::update::UpdateState;
    switch (updateService_->state()) {
    case UpdateState::Available:
        updateCheckUserInitiated_ = true;
        updateProgress_ = -1;
        updateService_->downloadUpdate();
        break;
    case UpdateState::Ready:
        promptInstallDownloadedUpdate();
        break;
    case UpdateState::Checking:
    case UpdateState::Downloading:
        break;
    default:
        startUpdateCheck(true);
        break;
    }
}

void MainWindow::refreshUpdateButton() {
    if (!updateButton_ || !updateService_) return;
    using vibez::update::UpdateState;

    QString text = QStringLiteral("Verificar atualizações");
    bool enabled = true;
    QString toolTip = QStringLiteral("Consulta as releases oficiais do VibeZ no GitHub.");
    switch (updateService_->state()) {
    case UpdateState::Checking:
        text = QStringLiteral("Verificando atualizações…");
        enabled = false;
        break;
    case UpdateState::UpToDate:
        text = QStringLiteral("Verificar atualizações");
        toolTip = QStringLiteral("Você já está na versão mais recente.");
        break;
    case UpdateState::Available:
        text = QStringLiteral("Baixar atualização %1").arg(updateService_->manifest().version);
        toolTip = QStringLiteral("Baixa e instala a nova versão automaticamente.");
        break;
    case UpdateState::Downloading:
        text = updateProgress_ >= 0
            ? QStringLiteral("Baixando atualização… %1%").arg(updateProgress_)
            : QStringLiteral("Baixando atualização…");
        enabled = false;
        break;
    case UpdateState::Ready:
        text = QStringLiteral("Reiniciar e instalar %1").arg(updateService_->manifest().version);
        toolTip = QStringLiteral("Fecha o VibeZ, instala a atualização e abre de novo.");
        break;
    case UpdateState::Failed:
        text = QStringLiteral("Tentar atualizar novamente");
        break;
    case UpdateState::Idle:
    default:
        break;
    }

    updateButton_->setText(text);
    updateButton_->setEnabled(enabled);
    updateButton_->setToolTip(toolTip);
}

void MainWindow::seedSettingsUpdateState(vibez::ui::SettingsDialog& dialog) {
    if (!updateService_) return;
    using vibez::update::UpdateState;
    switch (updateService_->state()) {
    case UpdateState::Available:
        dialog.setUpdateAvailable(updateService_->manifest().version, updateService_->manifest().notes);
        break;
    case UpdateState::UpToDate:
        dialog.setUpdateStatus(
            QStringLiteral("Você já está na versão mais recente (%1).")
                .arg(QStringLiteral(VIBEZ_VERSION_STRING)),
            false);
        break;
    case UpdateState::Checking:
        dialog.setUpdateStatus(QStringLiteral("Consultando atualizações…"), true);
        break;
    case UpdateState::Downloading:
        dialog.setUpdateStatus(QStringLiteral("Baixando a atualização…"), true);
        break;
    case UpdateState::Ready:
        dialog.setUpdateStatus(
            QStringLiteral("A atualização %1 já foi baixada; confirme a instalação na tela inicial.")
                .arg(updateService_->manifest().version),
            false);
        break;
    case UpdateState::Failed:
        dialog.setUpdateStatus(QStringLiteral("A última verificação falhou. Tente novamente."), false);
        break;
    case UpdateState::Idle:
    default:
        dialog.setUpdateStatus(
            QStringLiteral("Clique em verificar para consultar as releases oficiais do GitHub."), false);
        break;
    }
}

void MainWindow::recordUpdateCheck() {
    settings_.updates.lastCheckUtc = QDateTime::currentSecsSinceEpoch();
    settings_.Save();
}

void MainWindow::promptInstallDownloadedUpdate() {
    if (pendingInstallerPath_.isEmpty() || !updateService_) {
        startUpdateCheck(true);
        return;
    }
    const QString version = updateService_->manifest().version;
    const QMessageBox::StandardButton answer = QMessageBox::question(
        this, QStringLiteral("Atualização pronta"),
        QStringLiteral("O VibeZ %1 foi baixado e a assinatura foi conferida.\n\n"
                       "O programa vai fechar para instalar em silêncio e abrir de novo. Instalar agora?")
            .arg(version),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
    if (answer != QMessageBox::Yes) {
        statusBar()->showMessage(
            QStringLiteral("Atualização baixada. Use o botão da tela inicial para instalar."), 10000);
        return;
    }

    QString error;
    if (!vibez::update::LaunchUpdater(pendingInstallerPath_, version, error)) {
        QMessageBox::critical(this, QStringLiteral("Atualização"),
                              QStringLiteral("Não foi possível iniciar o atualizador:\n") + error);
        return;
    }
    appendLog(QStringLiteral("Instalando a atualização %1; o VibeZ vai reabrir.").arg(version));
    quitApplication();
}

void MainWindow::setupTray() {
    tray_ = new vibez::ui::TrayController(this);
    if (!tray_->isAvailable()) {
        // No notification area: hiding the window would strand the user, so the
        // original "close quits" behaviour is kept.
        delete tray_;
        tray_ = nullptr;
        qWarning("VibeZ: bandeja do Windows indisponivel; fechar encerra o cliente.");
        return;
    }

    connect(tray_, &vibez::ui::TrayController::openRequested, this, &MainWindow::restoreFromTray);
    connect(tray_, &vibez::ui::TrayController::quitRequested, this, &MainWindow::quitApplication);
    connect(tray_, &vibez::ui::TrayController::muteToggled, this, [this](const bool muted) {
        toggleMicrophone(!muted);
    });
    connect(tray_, &vibez::ui::TrayController::deafenToggled, this, &MainWindow::toggleDeafen);
    connect(tray_, &vibez::ui::TrayController::closeToTrayToggled, this, [this](const bool enabled) {
        settings_.tray.closeToTray = enabled;
        settings_.Save();
    });
    tray_->setCloseToTray(settings_.tray.closeToTray);
    tray_->show();
    syncTray();
}

void MainWindow::syncTray() {
    if (!tray_) return;

    QString nickname = settings_.identity.nickname;
    const quint32 selfId = controller_->sessionId();
    if (selfId != 0) {
        for (const auto& user : controller_->users()) {
            if (user.id == selfId) {
                nickname = QString::fromStdString(user.name);
                break;
            }
        }
    }
    tray_->setIdentity(nickname, controller_->isRunning());
    tray_->setMuted(muted_);
    tray_->setDeafened(deafened_);
}

void MainWindow::restoreFromTray() {
    if (isMinimized()) {
        showNormal();
    } else {
        show();
    }
    raise();
    activateWindow();
}

bool MainWindow::windowInForeground() const {
    return isVisible() && !isMinimized() && isActiveWindow();
}

void MainWindow::notifyIfAway(const QString& title, const QString& body) {
    if (!tray_ || windowInForeground()) return;
    qInfo("VibeZ: notificacao: %s - %s", qPrintable(title), qPrintable(body));
    tray_->notify(title, body);
}

void MainWindow::quitApplication() {
    if (quitting_) return;
    quitting_ = true;
    settings_.windowGeometry = saveGeometry();
    settings_.Save();
    releaseCapture();
    unregisterPushToTalkHotkey();
    unregisterGlobalHotkeys();
    controller_->stop();
    if (tray_) tray_->hide();
    close();
    // close() stops the event loop only while a window is visible; quitting from
    // the tray must work even when the window is hidden.
    QCoreApplication::quit();
}

void MainWindow::changeEvent(QEvent* event) {
    // Bringing the window back to the front while the Chat tab is visible means
    // the user is reading the conversation: the unread counter is stale.
    if (event->type() == QEvent::ActivationChange && isActiveWindow() &&
        chatStack_ && chatStack_->currentWidget() == chatView_ && unreadChat_ > 0) {
        unreadChat_ = 0;
        updateChatBadge();
    }
    QMainWindow::changeEvent(event);
}

void MainWindow::closeEvent(QCloseEvent* event) {
    settings_.windowGeometry = saveGeometry();
    settings_.Save();
    if (!quitting_ && tray_ && inRoom_ && settings_.tray.closeToTray) {
        // Closing while in a call hides the window instead of ending the
        // session; the tray menu keeps "Sair" as the real exit.
        event->ignore();
        hide();
        if (!trayHintShown_) {
            trayHintShown_ = true;
            tray_->notify(QStringLiteral("VibeZ continua rodando"),
                          QStringLiteral("A chamada segue ativa. Clique no ícone da bandeja para voltar."));
        }
        return;
    }

    if (!quitting_) {
        quitting_ = true;
        releaseCapture();
        unregisterPushToTalkHotkey();
        unregisterGlobalHotkeys();
        controller_->stop();
        if (tray_) tray_->hide();
    }
    QMainWindow::closeEvent(event);
}
