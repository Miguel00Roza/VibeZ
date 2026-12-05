#pragma once

#include "client/audio/MicProcessor.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace vibez::audio {

struct AudioConfig {
    std::wstring captureDeviceId;
    std::wstring playbackDeviceId;
    bool microphoneMuted{};
    bool systemAudioEnabled{};
    float masterVolume{1.0F};
    AudioProcessingSettings processing;
};

struct EncodedVoiceFrame {
    std::uint32_t sequence{};
    std::uint64_t timestamp{};
    std::vector<std::uint8_t> payload;
    // True when the payload is the shared computer sound instead of the mic.
    bool systemAudio{};
};

// Owns every audio thread. Capture -> Opus -> send callback and
// receive packet -> jitter -> Opus -> mixer -> WASAPI playback.
// Voice and system audio are independent streams so the receiver can adjust
// each volume separately.
class VoiceEngine {
public:
    using SendCallback = std::function<void(const EncodedVoiceFrame&)>;

    VoiceEngine();
    ~VoiceEngine();
    VoiceEngine(const VoiceEngine&) = delete;
    VoiceEngine& operator=(const VoiceEngine&) = delete;

    bool Start(const AudioConfig& config, SendCallback send, std::string& error);
    // Recreates the WASAPI streams after a device problem without dropping the
    // network session.
    bool Restart(std::string& error);
    // Switches devices and recreates the streams, keeping mute, gain, volumes
    // and the system audio state. Playback and capture fail independently: the
    // engine keeps running as long as one of them works.
    bool SetDevices(const std::wstring& captureDeviceId, const std::wstring& playbackDeviceId, std::string& error);
    void Stop();
    [[nodiscard]] bool IsRunning() const noexcept;

    void SetMicrophoneMuted(bool muted);
    [[nodiscard]] bool IsMicrophoneMuted() const noexcept;
    // Deafen silences every remote stream (voice and shared computer sound)
    // locally without touching the network state. The mixer keeps consuming the
    // jitter buffers, so undeafening resumes at the live position instead of
    // replaying stale audio.
    void SetDeafened(bool deafened);
    [[nodiscard]] bool IsDeafened() const noexcept;
    // Software gain applied to the microphone before Opus. 1.0 is unity.
    void SetMicrophoneGain(float gain);
    [[nodiscard]] float MicrophoneGain() const noexcept;
    // Adaptive Opus bitrate (bps) applied on the encoder thread. The network
    // layer nudges this down when peers report loss and back up when the link
    // recovers. Clamped to a sane voice range.
    void SetMicrophoneBitrate(int bitrate);
    // Echo cancellation, noise suppression, AGC and the VAD gate. Can be
    // changed live; the next captured frame uses the new switches.
    void SetAudioProcessing(const AudioProcessingSettings& settings);
    // Master playback volume for every remote participant (0..1).
    void SetMasterVolume(float volume);
    // False when the capture device could not be opened. The rest of the engine
    // (playback and the outgoing system audio) keeps working in that case.
    [[nodiscard]] bool MicrophoneRunning() const noexcept;
    [[nodiscard]] bool PlaybackRunning() const noexcept;
    [[nodiscard]] std::string MicrophoneError() const;
    [[nodiscard]] std::string PlaybackError() const;
    bool SetSystemAudioEnabled(bool enabled, std::string& error);
    [[nodiscard]] bool IsSystemAudioEnabled() const noexcept;
    void SetUserVolume(std::uint32_t userId, float volume);
    void SetUserMuted(std::uint32_t userId, bool muted);
    void SetUserScreenVolume(std::uint32_t userId, float volume);
    void RemoveUser(std::uint32_t userId);
    void SubmitPacket(std::uint32_t userId, bool systemAudio, std::uint32_t sequence, std::uint64_t timestamp,
                      std::span<const std::uint8_t> payload);
    [[nodiscard]] float LocalLevel() const noexcept;
    [[nodiscard]] float UserLevel(std::uint32_t userId) const;
    [[nodiscard]] float UserScreenLevel(std::uint32_t userId) const;
    // Number of media packets accepted into the per-user jitter buffers.
    [[nodiscard]] std::uint64_t ReceivedPackets() const noexcept;
    [[nodiscard]] std::uint64_t ReceivedSystemPackets() const noexcept;
    [[nodiscard]] std::string LastError() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace vibez::audio
