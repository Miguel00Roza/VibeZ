#pragma once

#include "client/audio/VoiceEngine.hpp"
#include "client/net/NetworkClient.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace vibez::client {

// Target bitrate used to pace outgoing screen frames. The UI uses the same
// value to bound the size of each JPEG so the sender queue does not overflow.
inline constexpr double kVideoTargetBitrateBps = 4000000.0;

struct ClientSessionConfig {
    NetworkConfig network;
    audio::AudioConfig audio;
    // When audio hardware or Opus is unavailable the session still connects;
    // the caller can inspect AudioRunning()/AudioError() and inform the user.
    bool enableAudio{true};
};

enum class VideoCodec { Jpeg, H264, JpegCompat };

// A complete screen frame reconstructed from UDP/TCP media fragments. The
// bytes are either a JPEG image or one H.264 Annex-B access unit, depending on
// codec; decoding happens in the UI layer so the network worker never blocks.
struct VideoFrame {
    std::uint32_t sessionId{};
    std::uint32_t frameId{};
    bool keyframe{};
    // True when a frame was lost or purged before this one. A predictive codec
    // such as H.264 cannot decode it, so the viewer waits for the next keyframe
    // instead of painting a broken reference chain.
    bool discontinuity{};
    VideoCodec codec{VideoCodec::Jpeg};
    std::vector<std::uint8_t> data;
};

// Shared core used by both the console client and (later) the Qt UI. It owns
// the network client and the voice engine and never blocks the caller:
// commands are handed to the network/audio workers, and incoming state is
// consumed through the event queue.
class ClientSession {
public:
    ClientSession();
    ~ClientSession();
    ClientSession(const ClientSession&) = delete;
    ClientSession& operator=(const ClientSession&) = delete;

    // Returns false only when the network client cannot start. Audio failures
    // are non-fatal and reported through AudioRunning()/AudioError().
    bool Start(const ClientSessionConfig& config, std::string& error);
    void Stop();
    // Recreates the WASAPI streams without dropping the network session.
    bool RestartAudio(std::string& error);
    // Switches microphone/output devices on a live session.
    bool SetAudioDevices(const std::wstring& captureDeviceId, const std::wstring& playbackDeviceId,
                         std::string& error);
    void SetMicrophoneGain(float gain);
    void SetMasterVolume(float volume);
    void SetAudioProcessing(const audio::AudioProcessingSettings& settings);

    [[nodiscard]] bool IsRunning() const noexcept;
    [[nodiscard]] bool AudioRunning() const noexcept;
    // Push-to-talk mutes only the local engine: the server keeps the state set
    // by SetMicrophoneMuted() and does not see a burst of control messages.
    void SetLocalMicrophoneMuted(bool muted);
    // Deafen is local-only, like push-to-talk: it mutes playback in the engine
    // and is never sent to the server.
    void SetDeafened(bool deafened);
    [[nodiscard]] bool IsDeafened() const noexcept;
    [[nodiscard]] bool MicrophoneRunning() const noexcept;
    [[nodiscard]] bool PlaybackRunning() const noexcept;
    [[nodiscard]] std::string MicrophoneError() const;
    [[nodiscard]] std::string AudioError() const;
    [[nodiscard]] ConnectionState State() const noexcept;
    [[nodiscard]] std::uint32_t SessionId() const noexcept;

    bool CreateChannel(const std::string& name);
    bool JoinChannel(std::uint32_t channelId);
    bool LeaveChannel();
    bool SetMicrophoneMuted(bool muted);
    bool SetSharing(bool sharing, std::uint16_t width, std::uint16_t height);
    bool SetSystemAudioEnabled(bool enabled, std::string& error);
    [[nodiscard]] bool SystemAudioEnabled() const noexcept;
    // Splits an encoded screen frame into MTU-safe packets. The caller owns
    // capture and encoding; this core only transports and reconstructs frames.
    // H.264 access units use VideoCodec::H264; anything else is treated as JPEG.
    bool SendVideoFrame(std::span<const std::uint8_t> payload, VideoCodec codec = VideoCodec::Jpeg,
                        bool keyframe = true);
    // True when the connected server accepted the H.264 capability. Both sides
    // must advertise it: an old server relays only JPEG.
    [[nodiscard]] bool ServerSupportsH264() const noexcept;
    // Whether the JPEG companion is currently consumed by a web viewer or a
    // legacy peer (server hint). Safe to poll from the encode worker.
    [[nodiscard]] bool CompanionNeeded() const noexcept;
    // Paces outgoing video to this bitrate. The UI uses the same value to bound
    // each JPEG so the sender queue never has to drop frames.
    void SetVideoBitrate(double bitrateBps) noexcept;
    // Current outgoing target after congestion control, including the cap used
    // on the reliable TCP tunnel. Encoders should follow this instead of the
    // user's ceiling so a backed-off link is not overflowed.
    [[nodiscard]] double VideoBitrateTarget() const noexcept;
    bool RequestKeyframe(std::uint32_t targetSessionId);
    bool SendChat(const std::string& text);
    bool SendTyping();
    // Transport control and read-only statistics used by the network panel.
    void SetForceTcpMedia(bool force);
    [[nodiscard]] bool ForceTcpMedia() const noexcept;
    [[nodiscard]] NetworkSummary NetworkSnapshot() const;
    using VideoFrameCallback = std::function<void(const VideoFrame&)>;
    void SetVideoFrameCallback(VideoFrameCallback callback);

    void SetUserVolume(std::uint32_t userId, float volume);
    void SetUserMuted(std::uint32_t userId, bool muted);
    void SetUserScreenVolume(std::uint32_t userId, float volume);
    [[nodiscard]] float LocalLevel() const noexcept;
    [[nodiscard]] float UserLevel(std::uint32_t userId) const;
    [[nodiscard]] float UserScreenLevel(std::uint32_t userId) const;
    [[nodiscard]] std::uint64_t ReceivedPackets() const noexcept;
    [[nodiscard]] std::uint64_t ReceivedSystemPackets() const noexcept;

    [[nodiscard]] std::optional<NetworkEvent> TryPopEvent();
    [[nodiscard]] std::vector<NetworkEvent> PopEvents();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace vibez::client
