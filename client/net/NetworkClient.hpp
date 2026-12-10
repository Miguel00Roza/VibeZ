#pragma once

#include "client/net/NetworkEvents.hpp"
#include "common/protocol/Protocol.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <string_view>
#include <vector>

namespace vibez::client {

struct NetworkConfig {
    std::string host{"127.0.0.1"};
    std::uint16_t port{};
    std::string nickname{"Guest"};
    std::string token;
    bool autoReconnect{true};
    // Force the TCP media tunnel even when UDP is healthy. The tunnel is also
    // selected automatically when the server advertises support and no UDP
    // keepalive echo arrives.
    bool forceTcpMedia{false};
};

struct PeerNetworkStats {
    std::uint32_t userId{};
    double rttMs{-1.0};
    double lossFraction{};
    double jitterMs{};
    double bitrateBps{};
    bool video{};
    bool audio{};
};

// Counters that describe the local video pipeline. Filled in by ClientSession
// on top of the transport snapshot; the network worker itself only owns the
// queue/bytes half.
struct MediaPipelineStats {
    double targetBitrateBps{};
    double sendFps{};
    double sendBytesPerSecond{};
    double receiveFps{};
    std::uint64_t framesSent{};
    std::uint64_t framesReceived{};
    // Complete frames discarded on arrival because they were older than the
    // frame already delivered (late UDP datagrams or retransmits).
    std::uint64_t framesDropped{};
};

// Read-only view of the transport used by the statistics panel. It is sampled
// from the worker-owned counters and never gates the media path.
struct NetworkSummary {
    bool running{};
    bool udpVerified{};
    bool tcpMedia{};
    std::uint16_t protocolVersion{};
    double serverRttMs{-1.0};
    double outboundLoss{};
    std::uint64_t bytesSent{};
    std::uint64_t bytesReceived{};
    std::uint64_t nacksSent{};
    std::uint64_t retransmits{};
    // Keyframes the local viewer asked a sender to produce (receiver recovery).
    std::uint64_t keyframeRequests{};
    // Client-side TCP tunnel pressure. Always zero while UDP carries media.
    std::size_t outboundQueueBytes{};
    std::size_t outboundQueueMessages{};
    std::uint64_t outboundDroppedMessages{};
    std::uint64_t outboundDroppedBytes{};
    MediaPipelineStats media;
    std::vector<PeerNetworkStats> peers;
};

// A fully validated media datagram. The payload excludes the protocol header.
struct MediaPacket {
    protocol::MediaType type{};
    std::uint32_t sessionId{};
    std::uint32_t sequence{};
    std::uint64_t timestamp{};
    std::uint8_t flags{};
    std::uint32_t frameId{};
    std::uint16_t fragmentIndex{};
    std::uint16_t fragmentCount{1};
    std::vector<std::uint8_t> payload;
};

// Owns one worker thread that performs TCP control I/O and UDP media I/O.
// Media callbacks are invoked on that worker thread and must return quickly;
// the voice/video pipeline only copies or enqueues data there.
class NetworkClient {
public:
    using MediaSink = std::function<void(const MediaPacket&)>;

    NetworkClient();
    ~NetworkClient();
    NetworkClient(const NetworkClient&) = delete;
    NetworkClient& operator=(const NetworkClient&) = delete;

    // Starts asynchronously. Returns false only for invalid configuration or
    // WSA startup failure; an unreachable server is reported through
    // StateChanged(Reconnecting) and retried when autoReconnect is set.
    bool Start(const NetworkConfig& config, std::string& error);
    void Stop();

    [[nodiscard]] bool IsRunning() const noexcept;
    [[nodiscard]] ConnectionState State() const noexcept;
    // Zero until the server accepted the Hello message.
    [[nodiscard]] std::uint32_t SessionId() const noexcept;

    // Control messages are sent on the worker-owned TCP socket. The request id
    // is assigned automatically and returned through the event queue for
    // Error events; it is not otherwise correlated here.
    bool SendControl(protocol::ControlType type, std::span<const std::uint8_t> payload = {});

    // The session id is added automatically once Hello has been accepted.
    // systemAudio selects the independent shared-computer-sound stream.
    bool SendAudio(std::uint32_t sequence, std::uint64_t timestamp, std::span<const std::uint8_t> payload,
                   bool systemAudio = false);
    bool SendKeepalive();
    bool SendVideo(std::uint32_t sequence, std::uint64_t timestamp, std::uint8_t flags, std::uint32_t frameId,
                   std::uint16_t fragmentIndex, std::uint16_t fragmentCount,
                   std::span<const std::uint8_t> payload);
    bool RequestKeyframe(std::uint32_t targetSessionId);
    bool SendChat(std::string_view text);
    // Ephemeral "I am typing" tick; the server relays it to the channel.
    bool SendTyping();

    void SetAudioSink(MediaSink sink);
    void SetVideoSink(MediaSink sink);

    // Runtime toggle for the settings dialog. Forcing TCP keeps media on the
    // control connection; turning it off returns to UDP (or to the automatic
    // fallback when the UDP path is still unverified).
    void SetForceTcpMedia(bool force);
    [[nodiscard]] bool ForceTcpMedia() const noexcept;
    // True while media travels inside the TCP control connection, whether the
    // user forced it or the UDP probe/echo timed out. Read lock-free.
    [[nodiscard]] bool TcpMediaActive() const noexcept;
    // True only after the server advertised H.264 in HelloAccepted. Media must
    // stay on JPEG when either side lacks the capability.
    [[nodiscard]] bool ServerSupportsH264() const noexcept;
    // True while someone consumes the low-rate JPEG companion (web viewer or a
    // legacy/non-H.264 peer). The server keeps this up to date; it stays true
    // until the first hint arrives so old servers keep the browser working.
    [[nodiscard]] bool CompanionNeeded() const noexcept;
    [[nodiscard]] std::uint16_t NegotiatedVersion() const noexcept;
    [[nodiscard]] NetworkSummary Snapshot() const;

    [[nodiscard]] std::optional<NetworkEvent> TryPopEvent();
    [[nodiscard]] std::vector<NetworkEvent> PopEvents();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace vibez::client
