#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace vibez::protocol {

// Control protocol v5 adds capability negotiation, latency/loss reports, NACK
// retransmission and the TCP media fallback tunnel. The server still accepts v4
// clients during the transition; media headers intentionally stay at v4 so the
// datagram relay remains compatible with both versions.
constexpr std::uint16_t kProtocolVersion = 5;
constexpr std::uint16_t kMinProtocolVersion = 4;
constexpr std::uint16_t kMediaProtocolVersion = 4;
constexpr std::uint32_t kControlMagic = 0x56495A45; // "VIZE"
constexpr std::uint32_t kMediaMagic = 0x565A4D31;   // "VZM1"
constexpr std::size_t kMaxControlPayload = 64 * 1024;
constexpr std::size_t kMaxMediaPayload = 1200;
constexpr std::size_t kMediaHeaderSize = 34;
// Largest datagram that can carry a full media payload. Receive buffers must be
// at least this big: Winsock drops a datagram (WSAEMSGSIZE) when the buffer is
// smaller, which silently loses every full-size video fragment.
constexpr std::size_t kMaxMediaDatagram = kMediaHeaderSize + kMaxMediaPayload;
// H.264 keyframes are much larger than a JPEG frame at the same resolution.
// 8 MiB covers a 1440p IDR with headroom while the fragment count keeps every
// frame representable in the 16-bit header field (8 MiB / 1200 = ~6991).
constexpr std::size_t kMaxVideoFrameBytes = 8 * 1024 * 1024;
constexpr std::size_t kMaxVideoFragments = 8192;
constexpr std::uint8_t kMediaFlagKeyframe = 0x01;
// Marks an audio datagram that carries the shared computer sound instead of
// the microphone. Two independent streams let the receiver control the voice
// and the screen-audio volume separately. On video datagrams the same bit
// marks an H.264 access unit instead.
constexpr std::uint8_t kMediaFlagSystemAudio = 0x02;
// Video flags. The media header stays at v4; these bits are only meaningful on
// video datagrams, and the server filters each codec so a client never receives
// bytes its decoder cannot handle.
constexpr std::uint8_t kMediaFlagCodecH264 = 0x02;
// A low-rate JPEG companion stream. It is delivered to the web viewer and to
// participants that did not advertise H.264 support, keeping old clients and
// the browser working while a capable sender uses H.264.
constexpr std::uint8_t kMediaFlagCodecJpegCompat = 0x04;
constexpr std::uint8_t kMediaFlagVideoMask =
    kMediaFlagKeyframe | kMediaFlagCodecH264 | kMediaFlagCodecJpegCompat;
// H.264 negotiated in the v5 Hello capability mask.
constexpr std::uint32_t kCapabilityH264 = 1u << 5;

// Feature bits exchanged in the v5 Hello. A peer must only receive messages it
// advertised: the server drops stats/NACK traffic for v4 clients instead of
// breaking their decoder.
constexpr std::uint32_t kCapabilityStats = 1u << 0;
constexpr std::uint32_t kCapabilityNack = 1u << 1;
constexpr std::uint32_t kCapabilityTcpMedia = 1u << 2;
constexpr std::uint32_t kCapabilityAdaptiveBitrate = 1u << 3;
constexpr std::uint32_t kCapabilityIpv6 = 1u << 4;
// The peer understands ControlType::ViewerHint. The server only sends the hint
// to clients that set it, so a low-rate JPEG companion can be skipped when no
// web viewer or legacy peer needs it without disturbing older clients.
constexpr std::uint32_t kCapabilityCompanionHint = 1u << 6;
constexpr std::uint32_t kClientCapabilities =
    kCapabilityStats | kCapabilityNack | kCapabilityTcpMedia | kCapabilityAdaptiveBitrate | kCapabilityIpv6 |
    kCapabilityH264 | kCapabilityCompanionHint;
constexpr std::uint32_t kServerCapabilities = kClientCapabilities;

enum class ControlType : std::uint8_t {
    Hello = 1, HelloAccepted = 2, Error = 3, CreateChannel = 4, RemoveChannel = 5,
    JoinChannel = 6, LeaveChannel = 7, ChannelSnapshot = 8, PresenceSnapshot = 9, SetMuted = 10,
    SetSharing = 11, RequestKeyframe = 12, ChatMessage = 13, Typing = 14,
    // v5: latency probe, receiver statistics, retransmission requests and the
    // length-prefixed media tunnel used when UDP is blocked.
    Ping = 15, Pong = 16, ReceiverReport = 17, Nack = 18, TcpMedia = 19,
    // Optional (capability-gated) hint telling a sharer whether anyone needs
    // the low-rate JPEG companion (web viewer or non-H.264 peer). It is only
    // sent to clients that advertise kCapabilityCompanionHint, so older builds
    // never see an unknown type and the protocol stays compatible.
    ViewerHint = 20,
};

enum class MediaType : std::uint8_t { Audio = 1, Video = 2, Keepalive = 3 };

struct ControlMessage {
    ControlType type{};
    std::uint32_t requestId{};
    std::vector<std::uint8_t> payload;
    // Wire version read from the packet. Encoding defaults to the current
    // version so existing aggregate initialisers keep working.
    std::uint16_t version{kProtocolVersion};
};

struct MediaHeader {
    MediaType type{};
    std::uint32_t sessionId{};
    std::uint32_t sequence{};
    std::uint64_t timestamp{};
    std::uint16_t payloadSize{};
    std::uint8_t flags{};
    std::uint32_t frameId{};
    std::uint16_t fragmentIndex{};
    std::uint16_t fragmentCount{1};
    std::uint16_t version{kMediaProtocolVersion};

    [[nodiscard]] bool IsKeyframe() const noexcept { return (flags & kMediaFlagKeyframe) != 0; }
    [[nodiscard]] bool IsH264() const noexcept { return (flags & kMediaFlagCodecH264) != 0; }
    [[nodiscard]] bool IsJpegCompat() const noexcept { return (flags & kMediaFlagCodecJpegCompat) != 0; }
};

class Writer {
public:
    void U8(std::uint8_t value); void U16(std::uint16_t value); void U32(std::uint32_t value); void U64(std::uint64_t value);
    bool String(const std::string& value, std::size_t maxLength = 255); void Bytes(std::span<const std::uint8_t> bytes);
    [[nodiscard]] const std::vector<std::uint8_t>& Data() const noexcept;
private: std::vector<std::uint8_t> data_;
};

class Reader {
public:
    explicit Reader(std::span<const std::uint8_t> bytes) noexcept;
    [[nodiscard]] bool U8(std::uint8_t& value); [[nodiscard]] bool U16(std::uint16_t& value); [[nodiscard]] bool U32(std::uint32_t& value); [[nodiscard]] bool U64(std::uint64_t& value);
    [[nodiscard]] bool String(std::string& value, std::size_t maxLength = 255); [[nodiscard]] std::size_t Remaining() const noexcept;
private: std::span<const std::uint8_t> bytes_; std::size_t offset_{};
};

[[nodiscard]] std::vector<std::uint8_t> EncodeControl(const ControlMessage& message);
[[nodiscard]] std::optional<ControlMessage> DecodeControl(std::span<const std::uint8_t> packet);
[[nodiscard]] std::optional<ControlMessage> TryReadControl(std::vector<std::uint8_t>& stream);
[[nodiscard]] std::vector<std::uint8_t> EncodeMediaHeader(const MediaHeader& header);
[[nodiscard]] std::optional<MediaHeader> DecodeMediaHeader(std::span<const std::uint8_t> packet);

} // namespace vibez::protocol
