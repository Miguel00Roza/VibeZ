#pragma once

#include "client/core/ClientSession.hpp"
#include "common/ReconnectPolicy.hpp"

#include <QObject>
#include <QByteArray>
#include <QString>
#include <QTimer>

#include <cstdint>
#include <memory>
#include <vector>

// Qt adapter around ClientSession. Networking and audio stay on their worker
// threads; this object only polls the event queue from the GUI thread and
// exposes plain Qt signals to the widgets.
class SessionController : public QObject {
    Q_OBJECT

public:
    explicit SessionController(QObject* parent = nullptr);
    ~SessionController() override;

    bool start(const QString& host, quint16 port, const QString& nickname, QString& error);
    void stop();
    [[nodiscard]] bool isRunning() const;

    // Devices used by the next start() and by applyAudioDevices(). An empty id
    // means "whatever Windows considers the default".
    void setAudioDevices(const QString& captureId, const QString& playbackId);
    bool applyAudioDevices(const QString& captureId, const QString& playbackId, QString& error);
    void setMicrophoneGain(float gain);
    void setMasterVolume(float volume);
    void setAudioProcessing(const vibez::audio::AudioProcessingSettings& settings);

    bool createChannel(const QString& name);
    bool joinChannel(quint32 channelId);
    bool leaveChannel();
    bool setMuted(bool muted);
    bool setSharing(bool sharing, quint16 width, quint16 height);
    bool setSystemAudioEnabled(bool enabled, QString& error);
    [[nodiscard]] bool systemAudioEnabled() const;
    bool sendScreenFrame(const QByteArray& payload, bool keyframe = false,
                         vibez::client::VideoCodec codec = vibez::client::VideoCodec::Jpeg);
    [[nodiscard]] bool serverSupportsH264() const;
    // Server hint: whether the JPEG companion still has a consumer. Safe to
    // read from the share encode worker (backed by an atomic).
    [[nodiscard]] bool companionNeeded() const;
    void setVideoBitrate(double bitrateBps);
    // Congestion-controlled outgoing target (already includes the TCP cap).
    [[nodiscard]] double videoBitrateTarget() const;
    // Forces media over the control connection instead of UDP. Useful when a
    // firewall blocks UDP but TCP works.
    void setForceTcpMedia(bool force);
    [[nodiscard]] bool forceTcpMedia() const;
    [[nodiscard]] vibez::client::NetworkSummary networkSummary() const;
    bool requestKeyframe(quint32 targetId);
    bool sendChat(const QString& text);
    bool sendTyping();
    void setUserVolume(quint32 userId, float volume);
    void setUserMuted(quint32 userId, bool muted);
    void setUserScreenVolume(quint32 userId, float volume);
    bool restartAudio(QString& error);
    // Push-to-talk mute: only the local engine changes; the server keeps the
    // state published by setMuted().
    void setLocalMuted(bool muted);
    // Deafen silences remote audio locally; the value is kept so it survives a
    // session restart.
    void setDeafened(bool deafened);
    [[nodiscard]] bool deafened() const;

    [[nodiscard]] vibez::client::ConnectionState state() const;
    [[nodiscard]] quint32 sessionId() const;
    // 1-based count of the current reconnect attempt (0 when connected).
    [[nodiscard]] quint32 reconnectAttempt() const;
    [[nodiscard]] const std::vector<vibez::client::ChannelInfo>& channels() const;
    [[nodiscard]] const std::vector<vibez::client::UserInfo>& users() const;
    [[nodiscard]] bool audioRunning() const;
    [[nodiscard]] bool microphoneRunning() const;
    [[nodiscard]] bool playbackRunning() const;
    [[nodiscard]] QString microphoneError() const;
    [[nodiscard]] QString audioError() const;
    [[nodiscard]] float localLevel() const;
    [[nodiscard]] float userLevel(quint32 userId) const;
    [[nodiscard]] float userScreenLevel(quint32 userId) const;
    [[nodiscard]] quint64 receivedPackets() const;
    [[nodiscard]] quint64 receivedSystemPackets() const;

signals:
    void connectionStateChanged();
    void sessionChanged();
    void channelsChanged();
    void usersChanged();
    void errorRaised(const QString& message);
    // The audio watchdog restarted the WASAPI streams after a device vanished.
    // `message` carries the reason; an empty message means it fully recovered.
    void audioRecovered();
    void audioRecoveryFailed(const QString& message);
    // The default Windows endpoint changed mid-call and the engine followed it.
    void audioDevicesSwitched();
    void keyframeRequested(quint32 requesterId);
    void videoFrameReceived(quint32 senderId, const QByteArray& payload, int codec, bool keyframe,
                            bool discontinuity);
    // True when the server accepted H.264 capability negotiation.
    void videoCodecCapabilityChanged(bool h264);
    void chatMessageReceived(quint32 senderId, const QString& senderName, const QString& text);
    // Someone in the current channel started typing. Cosmetic and ephemeral:
    // the UI keeps it visible for a few seconds and then forgets it.
    void typingReceived(quint32 senderId, const QString& senderName);
    void audioStateChanged();
    // Emitted when the transport switches between UDP and the TCP fallback.
    void transportChanged();

private slots:
    void pollEvents();

private:
    // Audio watchdog: restarts the WASAPI streams when a device disappears or
    // the user plugs in a new default endpoint mid-call. Both paths are
    // rate-limited by the same ReconnectPolicy.
    void checkAudioHealth();
    void pollDefaultAudioDevices();

    std::unique_ptr<vibez::client::ClientSession> session_;
    QTimer pollTimer_;
    QTimer audioWatchdog_;
    qint64 audioDownSinceMs_{};
    qint64 nextAudioRetryMs_{};
    vibez::ReconnectPolicy audioRetryPolicy_{1000, 15000, 4};
    bool audioWasHealthy_{};
    bool audioRecovering_{};
    bool deviceBaselineSet_{};
    QString defaultCaptureId_;
    QString defaultPlaybackId_;
    quint32 reconnectAttempt_{};
    std::uint32_t sessionId_{};
    std::vector<vibez::client::ChannelInfo> channels_;
    std::vector<vibez::client::UserInfo> users_;
    double videoBitrateBps_{vibez::client::kVideoTargetBitrateBps};
    bool forceTcpMedia_{};
    QString captureDeviceId_;
    QString playbackDeviceId_;
    float microphoneGain_{1.0F};
    float masterVolume_{1.0F};
    vibez::audio::AudioProcessingSettings audioProcessing_;
    bool deafened_{};
    bool running_{};
};
