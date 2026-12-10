#include "client/ui/SessionController.hpp"

#include "client/audio/WasapiDevices.hpp"

#include <QDateTime>

#include <span>
#include <utility>

SessionController::SessionController(QObject* parent) : QObject(parent) {
    pollTimer_.setInterval(20);
    connect(&pollTimer_, &QTimer::timeout, this, &SessionController::pollEvents);

    // Two seconds is fast enough to notice a headset being unplugged without
    // polling COM devices on every frame tick.
    audioWatchdog_.setInterval(2000);
    connect(&audioWatchdog_, &QTimer::timeout, this, [this] {
        checkAudioHealth();
        pollDefaultAudioDevices();
    });
}

SessionController::~SessionController() { stop(); }

bool SessionController::start(const QString& host, const quint16 port, const QString& nickname, QString& error) {
    stop();

    vibez::client::ClientSessionConfig config;
    config.network.host = host.toStdString();
    config.network.port = port;
    config.network.nickname = nickname.toStdString();
    config.network.token.clear();
    config.network.autoReconnect = true;
    config.network.forceTcpMedia = forceTcpMedia_;
    config.enableAudio = true;
    config.audio.captureDeviceId = captureDeviceId_.toStdWString();
    config.audio.playbackDeviceId = playbackDeviceId_.toStdWString();
    config.audio.processing = audioProcessing_;

    auto session = std::make_unique<vibez::client::ClientSession>();
    std::string startError;
    if (!session->Start(config, startError)) {
        error = QString::fromStdString(startError);
        return false;
    }

    session->SetMicrophoneGain(microphoneGain_);
    session->SetMasterVolume(masterVolume_);
    session->SetAudioProcessing(audioProcessing_);
    session->SetVideoBitrate(videoBitrateBps_);
    session->SetDeafened(deafened_);
    session->SetVideoFrameCallback([this](const vibez::client::VideoFrame& frame) {
        emit videoFrameReceived(frame.sessionId,
                                QByteArray(reinterpret_cast<const char*>(frame.data.data()),
                                           static_cast<qsizetype>(frame.data.size())),
                                static_cast<int>(frame.codec),
                                frame.keyframe,
                                frame.discontinuity);
    });

    session_ = std::move(session);
    running_ = true;
    reconnectAttempt_ = 0;
    audioWasHealthy_ = false;
    audioRecovering_ = false;
    audioDownSinceMs_ = 0;
    nextAudioRetryMs_ = 0;
    audioRetryPolicy_.Reset();
    deviceBaselineSet_ = false;
    pollTimer_.start();
    audioWatchdog_.start();
    pollDefaultAudioDevices();
    emit connectionStateChanged();
    emit audioStateChanged();
    return true;
}

void SessionController::stop() {
    pollTimer_.stop();
    audioWatchdog_.stop();
    reconnectAttempt_ = 0;
    audioWasHealthy_ = false;
    audioRecovering_ = false;
    audioDownSinceMs_ = 0;
    nextAudioRetryMs_ = 0;
    audioRetryPolicy_.Reset();
    deviceBaselineSet_ = false;
    defaultCaptureId_.clear();
    defaultPlaybackId_.clear();
    running_ = false;
    if (session_) {
        session_->SetVideoFrameCallback({});
        session_->Stop();
        session_.reset();
    }
    sessionId_ = 0;
    channels_.clear();
    users_.clear();
    emit connectionStateChanged();
    emit sessionChanged();
    emit channelsChanged();
    emit usersChanged();
    emit audioStateChanged();
}

bool SessionController::isRunning() const { return running_; }

bool SessionController::createChannel(const QString& name) {
    return session_ && session_->CreateChannel(name.toStdString());
}

bool SessionController::joinChannel(const quint32 channelId) {
    return session_ && session_->JoinChannel(channelId);
}

bool SessionController::leaveChannel() {
    return session_ && session_->LeaveChannel();
}

bool SessionController::setMuted(const bool muted) {
    return session_ && session_->SetMicrophoneMuted(muted);
}

bool SessionController::setSharing(const bool sharing, const quint16 width, const quint16 height) {
    return session_ && session_->SetSharing(sharing, width, height);
}

bool SessionController::setSystemAudioEnabled(const bool enabled, QString& error) {
    if (!session_) {
        error = QStringLiteral("Sessão não iniciada");
        return false;
    }
    std::string nativeError;
    const bool result = session_->SetSystemAudioEnabled(enabled, nativeError);
    error = QString::fromStdString(nativeError);
    return result;
}

bool SessionController::systemAudioEnabled() const { return session_ && session_->SystemAudioEnabled(); }

bool SessionController::sendScreenFrame(const QByteArray& payload, const bool keyframe,
                                        const vibez::client::VideoCodec codec) {
    if (!session_ || payload.isEmpty()) return false;
    return session_->SendVideoFrame(
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(payload.constData()),
                                      static_cast<std::size_t>(payload.size())),
        codec, keyframe);
}

bool SessionController::serverSupportsH264() const { return session_ && session_->ServerSupportsH264(); }

bool SessionController::companionNeeded() const { return session_ ? session_->CompanionNeeded() : true; }

void SessionController::setVideoBitrate(const double bitrateBps) {
    videoBitrateBps_ = bitrateBps;
    if (session_) session_->SetVideoBitrate(bitrateBps);
}

double SessionController::videoBitrateTarget() const {
    return session_ ? session_->VideoBitrateTarget() : vibez::client::kVideoTargetBitrateBps;
}

void SessionController::setForceTcpMedia(const bool force) {
    forceTcpMedia_ = force;
    if (session_) session_->SetForceTcpMedia(force);
}

bool SessionController::forceTcpMedia() const {
    return session_ ? session_->ForceTcpMedia() : forceTcpMedia_;
}

vibez::client::NetworkSummary SessionController::networkSummary() const {
    return session_ ? session_->NetworkSnapshot() : vibez::client::NetworkSummary{};
}

bool SessionController::requestKeyframe(const quint32 targetId) {
    return session_ && session_->RequestKeyframe(targetId);
}

bool SessionController::sendChat(const QString& text) {
    return session_ && session_->SendChat(text.toStdString());
}

bool SessionController::sendTyping() { return session_ && session_->SendTyping(); }

void SessionController::setUserVolume(const quint32 userId, const float volume) {
    if (session_) session_->SetUserVolume(userId, volume);
}

void SessionController::setUserMuted(const quint32 userId, const bool muted) {
    if (session_) session_->SetUserMuted(userId, muted);
}

void SessionController::setUserScreenVolume(const quint32 userId, const float volume) {
    if (session_) session_->SetUserScreenVolume(userId, volume);
}

bool SessionController::restartAudio(QString& error) {
    if (!session_) {
        error = QStringLiteral("Sessão não iniciada");
        return false;
    }
    std::string nativeError;
    const bool result = session_->RestartAudio(nativeError);
    error = QString::fromStdString(nativeError);
    emit audioStateChanged();
    return result;
}

vibez::client::ConnectionState SessionController::state() const {
    return session_ ? session_->State() : vibez::client::ConnectionState::Disconnected;
}

quint32 SessionController::reconnectAttempt() const { return reconnectAttempt_; }

void SessionController::setAudioDevices(const QString& captureId, const QString& playbackId) {
    captureDeviceId_ = captureId;
    playbackDeviceId_ = playbackId;
}

bool SessionController::applyAudioDevices(const QString& captureId, const QString& playbackId, QString& error) {
    captureDeviceId_ = captureId;
    playbackDeviceId_ = playbackId;
    if (!session_) {
        error.clear();
        return true; // Applied to the next connection.
    }
    std::string nativeError;
    const bool result = session_->SetAudioDevices(captureId.toStdWString(), playbackId.toStdWString(), nativeError);
    error = QString::fromStdString(nativeError);
    emit audioStateChanged();
    return result;
}

void SessionController::setMicrophoneGain(const float gain) {
    microphoneGain_ = gain;
    if (session_) session_->SetMicrophoneGain(gain);
}

void SessionController::setMasterVolume(const float volume) {
    masterVolume_ = volume;
    if (session_) session_->SetMasterVolume(volume);
}

void SessionController::setAudioProcessing(const vibez::audio::AudioProcessingSettings& settings) {
    audioProcessing_ = settings;
    if (session_) session_->SetAudioProcessing(settings);
}

void SessionController::setLocalMuted(const bool muted) {
    if (session_) session_->SetLocalMicrophoneMuted(muted);
}

void SessionController::setDeafened(const bool deafened) {
    deafened_ = deafened;
    if (session_) session_->SetDeafened(deafened);
}

bool SessionController::deafened() const { return deafened_; }

quint32 SessionController::sessionId() const { return sessionId_; }
const std::vector<vibez::client::ChannelInfo>& SessionController::channels() const { return channels_; }
const std::vector<vibez::client::UserInfo>& SessionController::users() const { return users_; }
bool SessionController::audioRunning() const { return session_ && session_->AudioRunning(); }
bool SessionController::microphoneRunning() const { return session_ && session_->MicrophoneRunning(); }
bool SessionController::playbackRunning() const { return session_ && session_->PlaybackRunning(); }
QString SessionController::microphoneError() const {
    return session_ ? QString::fromStdString(session_->MicrophoneError()) : QString();
}
QString SessionController::audioError() const {
    return session_ ? QString::fromStdString(session_->AudioError()) : QStringLiteral("Sessão não iniciada");
}
float SessionController::localLevel() const { return session_ ? session_->LocalLevel() : 0.0F; }
float SessionController::userLevel(const quint32 userId) const { return session_ ? session_->UserLevel(userId) : 0.0F; }
float SessionController::userScreenLevel(const quint32 userId) const { return session_ ? session_->UserScreenLevel(userId) : 0.0F; }
quint64 SessionController::receivedPackets() const { return session_ ? session_->ReceivedPackets() : 0; }
quint64 SessionController::receivedSystemPackets() const { return session_ ? session_->ReceivedSystemPackets() : 0; }

void SessionController::pollEvents() {
    if (!session_) return;

    bool stateChanged = false;
    bool sessionDataChanged = false;
    bool channelDataChanged = false;
    bool userDataChanged = false;
    bool transportDataChanged = false;

    while (const auto event = session_->TryPopEvent()) {
        using vibez::client::NetworkEvent;
        switch (event->type) {
        case NetworkEvent::Type::StateChanged:
            stateChanged = true;
            if (event->state == vibez::client::ConnectionState::Reconnecting) {
                reconnectAttempt_ = event->attempt;
            } else if (event->state == vibez::client::ConnectionState::Connected) {
                reconnectAttempt_ = 0;
            }
            if (event->state != vibez::client::ConnectionState::Connected && sessionId_ != 0) {
                sessionId_ = 0;
                sessionDataChanged = true;
            }
            break;
        case NetworkEvent::Type::HelloAccepted:
            sessionId_ = event->sessionId;
            sessionDataChanged = true;
            break;
        case NetworkEvent::Type::ChannelsUpdated:
            channels_ = event->channels;
            channelDataChanged = true;
            break;
        case NetworkEvent::Type::PresenceUpdated:
            users_ = event->users;
            userDataChanged = true;
            break;
        case NetworkEvent::Type::Error:
            emit errorRaised(QString::fromStdString(event->text));
            break;
        case NetworkEvent::Type::KeyframeRequest:
            emit keyframeRequested(event->sessionId);
            break;
        case NetworkEvent::Type::ChatMessage:
            emit chatMessageReceived(event->sessionId, QString::fromStdString(event->senderName),
                                     QString::fromStdString(event->text));
            break;
        case NetworkEvent::Type::Typing:
            emit typingReceived(event->sessionId, QString::fromStdString(event->senderName));
            break;
        case NetworkEvent::Type::TransportChanged:
            transportDataChanged = true;
            break;
        }
    }

    if (stateChanged) emit connectionStateChanged();
    if (sessionDataChanged) emit sessionChanged();
    if (channelDataChanged) emit channelsChanged();
    if (userDataChanged) emit usersChanged();
    if (transportDataChanged) emit transportChanged();
}

void SessionController::checkAudioHealth() {
    if (!session_ || session_->State() != vibez::client::ConnectionState::Connected) return;

    const bool microphoneOk = session_->MicrophoneRunning();
    const bool playbackOk = session_->PlaybackRunning();
    const qint64 now = QDateTime::currentMSecsSinceEpoch();

    if (microphoneOk && playbackOk) {
        audioDownSinceMs_ = 0;
        audioRetryPolicy_.Reset();
        audioWasHealthy_ = true;
        if (audioRecovering_) {
            audioRecovering_ = false;
            emit audioRecovered();
        }
        return;
    }

    // A machine that never had a working microphone must not have its engine
    // restarted forever: only babysit audio that already worked this session.
    if (!audioWasHealthy_) return;
    if (audioDownSinceMs_ == 0) {
        audioDownSinceMs_ = now;
        return;
    }
    // WasapiCapture/WasapiPlayback reopen the endpoint on their own while the
    // device is gone; give them a few seconds before rebuilding the engine.
    constexpr qint64 kGraceMs = 4000;
    if (now - audioDownSinceMs_ < kGraceMs) return;
    if (now < nextAudioRetryMs_) return;

    if (audioRetryPolicy_.exhausted()) {
        if (audioRecovering_) {
            audioRecovering_ = false;
            emit audioRecoveryFailed(QStringLiteral(
                "O áudio não voltou depois de várias tentativas. Use \"Reiniciar áudio\" ou confira o dispositivo no Windows."));
        }
        return;
    }

    audioRecovering_ = true;
    nextAudioRetryMs_ = now + audioRetryPolicy_.NextDelayMs();
    std::string nativeError;
    if (!session_->RestartAudio(nativeError) && !nativeError.empty()) {
        emit errorRaised(QString::fromStdString(nativeError));
    }
    emit audioStateChanged();
}

void SessionController::pollDefaultAudioDevices() {
    if (!session_) return;

    const QString capture = QString::fromStdWString(
        vibez::audio::DefaultAudioDeviceId(vibez::audio::AudioDeviceFlow::Capture));
    const QString playback = QString::fromStdWString(
        vibez::audio::DefaultAudioDeviceId(vibez::audio::AudioDeviceFlow::Render));

    if (!deviceBaselineSet_) {
        // The first sample describes the endpoint the streams were opened with.
        deviceBaselineSet_ = true;
        defaultCaptureId_ = capture;
        defaultPlaybackId_ = playback;
        return;
    }

    const bool captureChanged = capture != defaultCaptureId_;
    const bool playbackChanged = playback != defaultPlaybackId_;
    defaultCaptureId_ = capture;
    defaultPlaybackId_ = playback;
    if (!captureChanged && !playbackChanged) return;

    // A device pinned in the settings dialog wins over the Windows default;
    // only the endpoints left on "padrão do Windows" follow the change.
    const bool followsCapture = captureChanged && captureDeviceId_.isEmpty();
    const bool followsPlayback = playbackChanged && playbackDeviceId_.isEmpty();
    if (!followsCapture && !followsPlayback) return;
    if (session_->State() != vibez::client::ConnectionState::Connected) return;

    std::string nativeError;
    session_->RestartAudio(nativeError);
    // The streams now point at the new endpoint; the watchdog takes over if
    // they do not come up.
    audioDownSinceMs_ = 0;
    nextAudioRetryMs_ = 0;
    audioRetryPolicy_.Reset();
    emit audioDevicesSwitched();
    emit audioStateChanged();
}
