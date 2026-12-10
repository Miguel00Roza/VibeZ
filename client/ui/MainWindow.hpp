#pragma once

#include "client/capture/ScreenCapture.hpp"
#include "client/ui/PresenceDiff.hpp"
#include "client/ui/ChatHistoryStore.hpp"
#include "client/ui/ScreenStage.hpp"
#include "client/ui/SettingsStore.hpp"
#include "client/video/VideoCodec.hpp"
#include "client/video/VideoRecorder.hpp"

#include <QByteArray>
#include <QHash>
#include <QMainWindow>
#include <QSet>
#include <QString>

#include <memory>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <atomic>
#include <mutex>
#include <thread>

namespace vibez::ui {
class ChatInput;
class MemberList;
class ScreenViewer;
class SettingsDialog;
class StageWindow;
class TrayController;
}
class SessionController;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QSlider;
class QSpinBox;
class QStackedWidget;
class QTimer;
class QScreen;

namespace vibez::update {
class UpdateService;
}

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

    void setConnectionFields(const QString& host, quint16 port, const QString& nickname);
    void setAutoJoinChannel(quint32 channelId);

public slots:
    void connectToServer();

protected:
    void closeEvent(QCloseEvent* event) override;
    void changeEvent(QEvent* event) override;
    bool nativeEvent(const QByteArray& eventType, void* message, qintptr* result) override;

private:
    void buildUi();
    QWidget* buildConnectPage();
    QWidget* buildRoomPage();
    QWidget* buildRail();
    QWidget* buildSidebar();
    QWidget* buildContent();
    QWidget* buildUserPanel();
    QWidget* buildVoicePanel();
    QWidget* buildMemberPanel();

    void openSettings();
    void applyAppearance(const vibez::ui::AppearanceSettings& appearance);
    // Live transport statistics (ping/loss/jitter/bitrate) plus the Force-TCP
    // override. Opened from the server menu; the dialog polls the controller once
    // per second while it is open.
    void showNetworkStats();
    void applySettings(const vibez::ui::AppSettings& previous);
    void applyPushToTalkSettings();
    bool registerPushToTalkHotkey(const QString& sequence);
    void unregisterPushToTalkHotkey();
    void setPushToTalkHeld(bool held);
    void refreshMicButton();
    void refreshDeafenButton();
    void toggleDeafen(bool deafened);
    void registerGlobalHotkeys();
    void unregisterGlobalHotkeys();
    void refreshShareButtons();
    void refreshUserPanel();
    [[nodiscard]] QString audioDeviceSummary() const;

    void disconnectFromServer();
    void onConnectionStateChanged();
    void onSessionChanged();
    void resyncAfterReconnect();
    void onChannelsChanged();
    void onUsersChanged();
    void onJoinSelectedChannel();
    void onCreateChannel();
    void sendChat();
    void appendChat(const QString& author, quint32 userId, const QString& text);
    // Ephemeral typing state: throttled outbound ticks and the "Fulano está
    // digitando…" footer with a four-second TTL.
    void onTypingReceived(quint32 userId, const QString& name);
    void refreshTypingIndicator();
    void setChatMode(bool log);
    // Loads the local history of a channel into the chat view and resets the
    // unread counter. Called whenever the user joins a different channel.
    void reloadChatForChannel(quint32 channelId);
    void rebuildChatView();
    void updateChatBadge();
    [[nodiscard]] QString chatServerKey() const;
    void toggleMicrophone(bool active);
    void toggleSharing(bool sharing);
    // Stops the timer and the capture backend without touching the announced
    // sharing state; used by the stop path, clearRoom and the close handler.
    void releaseCapture();
    void restartAudio();
    void captureScreenFrame();
    void startShareEncodeWorker();
    void stopShareEncodeWorker();
    // True when the picture is identical to the last one sent, no keyframe was
    // requested and the periodic refresh is not due. Keeps the encoder and the
    // uplink idle while the shared screen is static.
    bool shouldSkipFrame(const QImage& image, bool keyframe);
    // NV12 equivalent: compares the whole frame (luma and chroma) so a static
    // screen is not re-encoded even when only the colour planes changed.
    bool shouldSkipFrameNv12(const vibez::capture::Nv12FramePtr& frame, bool keyframe);
    // `Buffered` means the encoder accepted the frame and still owes an access
    // unit; `EncoderFailed` is the only state that justifies falling back to
    // JPEG. A transport hiccup must never downgrade the whole share.
    enum class ShareFrameResult { Sent, Buffered, EncoderFailed };
    // Shared encoder setup for both the QImage and the NV12 input paths.
    bool prepareH264Encoder(int width, int height, int configuredFps, int bitrateMbps, bool keyframe);
    ShareFrameResult publishEncoded(vibez::video::EncodedFrame& encoded, bool keyframe);
    ShareFrameResult sendH264Frame(const QImage& image, bool keyframe, int fps, int bitrateMbps);
    // Encodes the GPU-converted NV12 buffer directly, avoiding the CPU colour
    // conversion and the extra full-frame copy on the H.264 path.
    ShareFrameResult sendH264FrameNv12(const vibez::capture::Nv12Frame& frame, bool keyframe, int fps,
                                       int bitrateMbps);
    void sendJpegCompanion(const QImage& image, int maxWidth, int quality);
    // Sends the JPEG companion at a rate that follows the server hint. Shared
    // by the encode worker and the timer fallback so both behave the same.
    void maybeSendCompanion(const QImage& image, int maxWidth, int quality, int captureFps);
    void maybeSendCompanionNv12(const vibez::capture::Nv12Frame& frame, int quality, int captureFps);
    void onVideoFrameReceived(quint32 senderId, const QByteArray& payload, int codec, bool keyframe,
                              bool discontinuity);
    // Requests an IDR at most once per second. Loss recovery needs it, but a
    // burst of drops must not turn into a burst of keyframe requests.
    void requestKeyframeThrottled(quint32 senderId);
    void startVideoDecodeWorker();
    void stopVideoDecodeWorker();
    void resetVideoDecodeWorker();
    void onDecodedVideoFrame(quint32 senderId, QImage image, int codec, bool keyframe, bool failed);
    void toggleRecording(bool active);
    void stopRecording(const QString& reason);
    void writeRecordingFrame(const QImage& image);

    // Participant-centric screen viewing: clicking a sharer (or the banner)
    // opens one pop-out window, and only that stream is decoded and drawn.
    // Full screen and PiP mirror the same frame in auxiliary windows.
    void openStreamViewer(quint32 userId);
    void closeStreamViewer();
    void refreshShareBanner();
    void setStageMode(vibez::ui::ScreenStage::Mode mode, bool remember = true);
    void toggleStageFullScreen();
    void toggleStagePip();
    void closeStageWindows();
    void pushViewerFrame();

    void refreshMemberList();
    void updateLevels();
    void updateAudioLabel();
    void updateStatusBar();

    // Per-user audio preferences survive restarts, keyed by nickname (session
    // ids change on every connection). applySavedUserAudio() runs once per new
    // participant; rememberUserAudio() snaps the in-memory settings, and the
    // regular Save() points write them to disk.
    void applySavedUserAudio();
    void rememberUserAudio(quint32 id);
    void showConnectPage();
    void showRoomPage();
    void clearRoom();
    void appendLog(const QString& message);
    [[nodiscard]] QString channelName(quint32 channelId) const;

    // Tray lifecycle. setupTray() is a no-op when the shell has no notification
    // area, and in that case closing the window keeps quitting the client.
    void setupTray();
    void syncTray();
    void restoreFromTray();
    void quitApplication();
    void notifyIfAway(const QString& title, const QString& body);
    [[nodiscard]] bool windowInForeground() const;

    // Signed GitHub release updates. setupUpdates() wires the service and
    // schedules the throttled startup check; everything else is driven by the
    // connect page button and the "Atualizações" settings page.
    void setupUpdates();
    void startUpdateCheck(bool userInitiated);
    void handleUpdateButton();
    void promptInstallDownloadedUpdate();
    void refreshUpdateButton();
    void seedSettingsUpdateState(vibez::ui::SettingsDialog& dialog);
    void recordUpdateCheck();

    SessionController* controller_{};
    QStackedWidget* pages_{};
    QWidget* connectPage_{};
    QWidget* roomPage_{};

    // Connect page
    QLineEdit* hostEdit_{};
    QSpinBox* portSpin_{};
    QLineEdit* nicknameEdit_{};
    QPushButton* connectButton_{};
    QLabel* connectStatus_{};
    QLabel* connectAudio_{};
    // Update state shown under the connect card. Hidden until configured by
    // refreshUpdateButton(), which is safe before setupUpdates() runs.
    QPushButton* updateButton_{};
    QLabel* versionLabel_{};

    // Shell
    QPushButton* railServerButton_{};
    QPushButton* railAddButton_{};
    QLabel* railBadge_{};
    QLabel* serverName_{};
    QPushButton* serverMenuButton_{};
    QLabel* statusPill_{};
    QLabel* headerChannel_{};
    QLabel* reconnectBanner_{};

    // Sidebar
    QListWidget* channelList_{};
    QLineEdit* newChannelEdit_{};
    QWidget* newChannelRow_{};
    QPushButton* newChannelButton_{};
    QLabel* currentChannel_{};
    QLabel* voiceStatus_{};
    QPushButton* micButton_{};
    QPushButton* deafenButton_{};
    QPushButton* shareButton_{};
    QPushButton* disconnectButton_{};
    QLabel* userAvatar_{};
    QLabel* userName_{};
    QLabel* userTag_{};
    QPushButton* settingsButton_{};
    QProgressBar* localLevel_{};

    // Content
    QPushButton* chatTabButton_{};
    QPushButton* logTabButton_{};
    QStackedWidget* chatStack_{};
    QPlainTextEdit* chatView_{};
    QPlainTextEdit* logView_{};
    QLabel* typingStatus_{};
    vibez::ui::ChatInput* chatInput_{};
    QWidget* shareBanner_{};
    QLabel* shareBannerLabel_{};
    QComboBox* shareBannerCombo_{};
    QPushButton* shareBannerButton_{};
    vibez::ui::ScreenViewer* streamViewer_{};
    vibez::ui::StageWindow* stageFullScreen_{};
    vibez::ui::StageWindow* stagePip_{};
    QPushButton* restartAudioButton_{};
    QLabel* audioLabel_{};

    // Members
    vibez::ui::MemberList* memberList_{};
    QLabel* memberCount_{};

    QHash<quint32, int> userVolumes_;
    QHash<quint32, int> userScreenVolumes_;
    QSet<quint32> userPlaybackMuted_;
    // Participants whose saved preferences were already applied this session.
    QSet<quint32> userAudioApplied_;
    QString lastAudioError_;
    quint32 autoJoinChannel_{};
    // Channel the user actually joined; restored after an automatic reconnect.
    quint32 currentChannelId_{};
    quint32 viewingUserId_{};
    vibez::ui::ScreenStage::Mode stageMode_{vibez::ui::ScreenStage::Mode::Fit};
    bool inRoom_{};
    bool muted_{};
    bool deafened_{};
    // True when deafen turned the microphone off, so undeafening only restores
    // a microphone the user had not muted on purpose.
    bool deafenMutedMic_{};
    bool sharing_{};
    int shareFps_{10};
    int shareJpegQuality_{55};
    int shareMaxWidth_{960};
    int shareBitrateMbps_{8};
    double shareEncodeScale_{1.0};
    qsizetype shareFrameBytes_{};
    // Last picture handed to the encoder. A static screen is not re-encoded and
    // re-sent on every tick; a periodic refresh keeps late viewers covered and
    // a keyframe request always bypasses the check.
    QImage lastShareImage_;
    vibez::capture::Nv12FramePtr lastShareNv12_;
    std::chrono::steady_clock::time_point lastShareSentAt_{};
    bool shareSystemAudio_{true};
    bool forceKeyframe_{};
    // WGC backend; `sharedScreen_` stays as the GDI fallback and as the monitor
    // geometry source when the OS refuses Graphics Capture.
    vibez::capture::ScreenCapture screenCapture_;
    vibez::capture::Source shareSource_;
    QScreen* sharedScreen_{};
    QTimer* shareTimer_{};
    // H.264 is preferred when the server and the local MFT support it. The
    // encoder is kept alive across frames so the MFT can use inter-frame
    // prediction; JPEG remains the fallback and also feeds the web viewer.
    std::unique_ptr<vibez::video::H264Encoder> h264Encoder_;
    std::unique_ptr<vibez::video::H264Decoder> h264Decoder_; // Used only if the decode worker is unavailable.
    std::unique_ptr<vibez::video::VideoRecorder> recorder_;
    struct ShareEncodeJob {
        QImage image;
        bool keyframe{};
        bool useH264{};
        int fps{};
        int jpegQuality{};
        int maxWidth{};
        int bitrateMbps{};
        // Present when the capture produced a GPU NV12 frame; the encoder reads
        // it directly and `image` stays null.
        vibez::capture::Nv12FramePtr nv12;
    };
    std::mutex shareEncodeMutex_;
    std::condition_variable shareEncodeReady_;
    std::deque<ShareEncodeJob> shareEncodeQueue_;
    std::thread shareEncodeThread_;
    bool shareEncodeStopping_{};
    bool shareEncoderFailed_{};
    // Logged once per share when the GPU NV12 conversion fails and the capture
    // quietly falls back to BGRA/JPEG.
    bool nv12FallbackLogged_{};
    struct VideoDecodeJob {
        quint32 senderId{};
        QByteArray payload;
        int codec{};
        bool keyframe{};
        int width{};
        int height{};
        bool reset{};
        // Set when frames were dropped before this one: the H.264 reference
        // chain is broken, so the decoder waits for the next keyframe.
        bool discontinuity{};
    };
    std::mutex videoDecodeMutex_;
    std::condition_variable videoDecodeReady_;
    std::deque<VideoDecodeJob> videoDecodeQueue_;
    std::thread videoDecodeThread_;
    bool videoDecodeStopping_{};
    qint64 recordingStartMs_{};
    QString recordingPath_;
    bool h264Sharing_{};
    bool h264DecodeBroken_{};
    qint64 lastH264FrameMs_{};
    // Throttles automatic keyframe requests caused by loss; an unthrottled
    // request per dropped frame would make a struggling decoder ask the sender
    // for an IDR 30 times a second and worsen the congestion.
    qint64 lastKeyframeRequestMs_{};
    // Touched by the encode worker and reset from the GUI thread when a share
    // starts, so it stays atomic.
    std::atomic<int> companionFrameCounter_{};
    QSize h264EncodeSize_;
    // Announced sharing size, republished to the server after a reconnect.
    quint16 shareWidth_{};
    quint16 shareHeight_{};

    vibez::ui::AppSettings settings_;
    // Chat with memory: one JSONL file per server + channel, plus the entries
    // currently rendered so grouping can be recomputed after a history load.
    vibez::ui::ChatHistoryStore chatStore_;
    QVector<vibez::ui::ChatEntry> chatEntries_;
    QString serverKey_;
    quint32 chatHistoryChannel_{};
    int unreadChat_{};
    QHash<quint32, QString> typingUsers_;
    QHash<quint32, qint64> typingUntilMs_;
    QTimer* typingTimer_{};
    qint64 lastTypingSentMs_{};
    int pushToTalkVirtualKey_{};
    bool pushToTalkEnabled_{};
    bool pushToTalkHeld_{};
    QTimer* pushToTalkTimer_{};

    // Tray and notification state. `knownUsers_` mirrors the last presence
    // snapshot so joins, leaves and sharing changes can be announced once.
    vibez::ui::TrayController* tray_{};
    QHash<quint32, vibez::ui::PresenceUser> knownUsers_;
    bool presencePrimed_{};
    bool trayHintShown_{};
    bool quitting_{};
    bool reconnectNotified_{};

    // Update flow. The service owns the network and verification; the window
    // only mirrors the state on the button and asks before restarting.
    vibez::update::UpdateService* updateService_{};
    QString pendingInstallerPath_;
    int updateProgress_{-1};
    bool updateCheckUserInitiated_{};
    // The settings dialog is modal and mirrors the update state itself, so the
    // result handlers must not stack a second message box on top of it.
    bool updateDialogOpen_{};
    // True once a HelloAccepted has been processed for this connection; the
    // first one must not run the reconnect resync (it would duplicate the
    // channel join performed by --join-channel/auto-join).
    bool sessionSeen_{};
};
