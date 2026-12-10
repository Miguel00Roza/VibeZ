#pragma once

#include "common/net/H264Bitstream.hpp"
#include "common/protocol/Protocol.hpp"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace vibez::server {

// Public description of one participant that is currently sharing a screen.
struct SessionInfo {
    std::uint32_t id{};
    std::string name;
    std::uint32_t channelId{};
    std::string channel;
    bool sharing{};
    std::uint16_t width{};
    std::uint16_t height{};
};

// A participant as exposed to the web page. Only sharing sessions with at
// least one complete frame produce one of these.
struct StreamInfo {
    std::uint32_t id{};
    std::string name;
    std::uint32_t channelId{};
    std::string channel;
    std::uint16_t width{};
    std::uint16_t height{};
    double fps{};
    // True when an H.264 keyframe (and its SPS/PPS) already reached the hub.
    // The viewer page uses it to prefer WebCodecs and fall back to MJPEG.
    bool h264{};
};

// A complete JPEG frame plus the generation that identifies it. Consumers use
// the generation to wait for the next frame instead of polling.
struct StreamFrame {
    std::uint32_t sessionId{};
    std::uint64_t generation{};
    bool keyframe{};
    std::shared_ptr<const std::vector<std::uint8_t>> jpeg;
};

// One H.264 access unit converted to the length-prefixed form WebCodecs expects
// when a decoder is configured with the avcC description. `frameId` follows the
// sender counter so a consumer can notice a hole and wait for a fresh keyframe.
struct H264Frame {
    std::uint32_t sessionId{};
    std::uint64_t generation{};
    std::uint32_t frameId{};
    std::uint64_t timestampMs{};
    bool keyframe{};
    // Per-session delivery counter. A viewer that sees a jump here missed
    // frames that the hub dropped for a slow connection, so it must wait for a
    // keyframe even if no network loss happened on the relay path.
    std::uint64_t sequence{};
    // True when the hub had to discard a frame while assembling this stream (a
    // lost fragment, an expired frame or an overflowing queue). The browser must
    // wait for the next keyframe before decoding again because the reference
    // chain is broken. A plain frame-id gap is not a discontinuity: the sender
    // shares its counter with the JPEG companion.
    bool discontinuity{};
    std::shared_ptr<const std::vector<std::uint8_t>> sample;
};

// Parameters required to start a browser decoder: the codec string and the
// avcC description built from the SPS/PPS of the last keyframe.
struct H264Format {
    std::uint32_t sessionId{};
    std::uint16_t width{};
    std::uint16_t height{};
    double fps{};
    std::string codec;
    std::vector<std::uint8_t> avcC;
};

// Reassembles the JPEG fragments that the relay loop already sees and keeps
// the latest complete frame per sharing session. The web server reads frames
// from here; the relay path only pays a short mutex and a copy per fragment.
//
// The hub never trusts the network: frames are accepted only for sessions the
// server marked as sharing, incomplete frames are dropped after two seconds and
// a session can never hold more than a handful of partial frames or one full
// frame in memory.
class ScreenStreamHub {
public:
    ScreenStreamHub() = default;
    ScreenStreamHub(const ScreenStreamHub&) = delete;
    ScreenStreamHub& operator=(const ScreenStreamHub&) = delete;

    // Replaces the known participant list. Frame state for surviving sessions
    // is preserved; sessions that stop sharing lose their pending and last
    // frames, and sessions that disappear are removed entirely.
    void SyncSessions(const std::vector<SessionInfo>& sessions);

    // Called for every validated video datagram relayed by the server.
    void PushFragment(const protocol::MediaHeader& header, std::span<const std::uint8_t> payload);

    // Sharing sessions that currently have a frame, newest sharer first.
    [[nodiscard]] std::vector<StreamInfo> Streams() const;

    // Latest frame of a session, or of the newest sharer when id is 0.
    [[nodiscard]] std::optional<StreamFrame> LatestFrame(std::uint32_t sessionId) const;

    // Blocks until the selected session publishes a frame newer than
    // lastGeneration. With sessionId == 0 the newest sharer is followed, so the
    // stream survives a different participant starting to share.
    [[nodiscard]] std::optional<StreamFrame> WaitForFrame(std::uint32_t sessionId, std::uint64_t lastGeneration,
                                                          std::chrono::milliseconds timeout);

    // H.264 companion for the browser. It is assembled in a separate pending
    // map so the JPEG frames pushed for the MJPEG endpoint can never collide
    // with the H.264 frame ids, and it is exposed only through its own route.
    [[nodiscard]] std::optional<H264Format> H264FormatFor(std::uint32_t sessionId) const;

    // Oldest buffered H.264 access unit newer than lastGeneration. With
    // sessionId == 0 the newest H.264 sharer is followed.
    [[nodiscard]] std::optional<H264Frame> WaitForH264Frame(std::uint32_t sessionId, std::uint64_t lastGeneration,
                                                           std::chrono::milliseconds timeout);

    // Asks the relay loop to send a fresh keyframe to the sharer. Called by the
    // web server when a browser opens the H.264 route or a discontinuity is
    // detected; the request is throttled per session.
    bool RequestKeyframe(std::uint32_t sessionId);

    // Consumes a pending keyframe request. The relay loop uses this to emit the
    // RequestKeyframe control message to the sender.
    bool TakeKeyframeRequest(std::uint32_t sessionId);

    // Newest sharing session id, or 0 when nobody is sharing.
    [[nodiscard]] std::uint32_t NewestSession() const;

    void Clear();

private:
    static constexpr std::size_t kMaxPendingFramesPerSession = 4;
    static constexpr std::int64_t kPendingFrameTimeoutMs = 2000;
    static constexpr std::size_t kMaxQueuedH264Frames = 3;
    static constexpr std::size_t kMaxQueuedH264Bytes = 12 * 1024 * 1024;
    static constexpr std::int64_t kKeyframeRequestIntervalMs = 500;

    struct PendingFrame {
        std::uint32_t frameId{};
        std::uint16_t fragmentCount{};
        bool keyframe{};
        std::size_t totalBytes{};
        std::size_t receivedCount{};
        std::int64_t firstSeenMs{};
        std::vector<std::vector<std::uint8_t>> fragments;
        std::vector<bool> received;
    };

    struct SessionStream {
        SessionInfo info;
        std::unordered_map<std::uint32_t, PendingFrame> pending;
        std::unordered_map<std::uint32_t, PendingFrame> pendingH264;
        std::shared_ptr<const std::vector<std::uint8_t>> latest;
        std::uint64_t latestGeneration{};
        bool latestKeyframe{};
        std::int64_t lastFrameMs{};
        std::int64_t sharingSinceMs{};
        std::int64_t fpsWindowStartMs{};
        std::uint32_t fpsFrames{};
        double fps{};
        std::shared_ptr<const net::AvcConfig> h264Config;
        std::deque<H264Frame> h264Frames;
        std::size_t h264Bytes{};
        std::int64_t lastH264Ms{};
        bool keyframeRequested{};
        std::int64_t lastKeyframeRequestMs{};
        // Set as soon as the hub knows it skipped part of the H.264 chain. The
        // next published frame carries the flag and the browser resyncs.
        bool h264Discontinuity{};
        // Highest H.264 frame id already published, plus one. 0 means none.
        std::uint64_t h264HighWater{};
        // Monotonic counter of published H.264 access units, used by each HTTP
        // viewer to notice a gap caused by its own backpressure.
        std::uint64_t h264Sequence{};
    };

    [[nodiscard]] static std::int64_t NowMilliseconds();
    void ExpirePending(SessionStream& stream, std::int64_t now);
    void ExpirePendingH264(SessionStream& stream, std::int64_t now);
    void Publish(SessionStream& stream, const PendingFrame& pending, std::int64_t now);
    void PublishH264(SessionStream& stream, const PendingFrame& pending, std::uint64_t timestampMs,
                     std::int64_t now);
    void PushH264Fragment(const protocol::MediaHeader& header, std::span<const std::uint8_t> payload);
    [[nodiscard]] std::uint32_t NewestSessionLocked() const;
    [[nodiscard]] std::uint32_t NewestH264SessionLocked() const;
    [[nodiscard]] StreamFrame FrameLocked(const SessionStream& stream) const;

    mutable std::mutex mutex_;
    std::condition_variable frameReady_;
    std::condition_variable h264Ready_;
    std::unordered_map<std::uint32_t, SessionStream> streams_;
    std::uint64_t generation_{};
    std::uint64_t h264Generation_{};
    // Monotonic counter that orders sharers by when they started sharing.
    std::int64_t sharingClock_{};
};

} // namespace vibez::server
