#include "server/src/ScreenStream.hpp"

#include <algorithm>
#include <iterator>
#include <utility>

namespace vibez::server {

std::int64_t ScreenStreamHub::NowMilliseconds() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

void ScreenStreamHub::SyncSessions(const std::vector<SessionInfo>& sessions) {
    std::lock_guard lock(mutex_);
    std::unordered_map<std::uint32_t, SessionStream> next;
    next.reserve(sessions.size());

    for (const auto& info : sessions) {
        SessionStream stream;
        bool wasSharing = false;
        if (const auto existing = streams_.find(info.id); existing != streams_.end()) {
            wasSharing = existing->second.info.sharing;
            stream = std::move(existing->second);
        }

        if (wasSharing && !info.sharing) {
            // The participant stopped sharing: drop every pending fragment and
            // the last frame so the web page cannot display a stale screen.
            stream.pending.clear();
            stream.pendingH264.clear();
            stream.latest.reset();
            stream.latestGeneration = 0;
            stream.latestKeyframe = false;
            stream.lastFrameMs = 0;
            stream.fps = 0;
            stream.fpsFrames = 0;
            stream.fpsWindowStartMs = 0;
            stream.h264Config.reset();
            stream.h264Frames.clear();
            stream.h264Bytes = 0;
            stream.lastH264Ms = 0;
            stream.keyframeRequested = false;
            stream.lastKeyframeRequestMs = 0;
            stream.h264Discontinuity = false;
            stream.h264HighWater = 0;
            stream.h264Sequence = 0;
        }

        if (info.sharing) {
            if (!wasSharing) stream.sharingSinceMs = ++sharingClock_;
        } else {
            stream.sharingSinceMs = 0;
        }

        stream.info = info;
        next.emplace(info.id, std::move(stream));
    }

    streams_.swap(next);
    frameReady_.notify_all();
    h264Ready_.notify_all();
}

void ScreenStreamHub::ExpirePending(SessionStream& stream, const std::int64_t now) {
    for (auto it = stream.pending.begin(); it != stream.pending.end();) {
        if (now - it->second.firstSeenMs > kPendingFrameTimeoutMs) it = stream.pending.erase(it);
        else ++it;
    }
}

void ScreenStreamHub::ExpirePendingH264(SessionStream& stream, const std::int64_t now) {
    for (auto it = stream.pendingH264.begin(); it != stream.pendingH264.end();) {
        if (now - it->second.firstSeenMs > kPendingFrameTimeoutMs) {
            // A frame that never completed is a hole in the reference chain.
            stream.h264Discontinuity = true;
            it = stream.pendingH264.erase(it);
        } else {
            ++it;
        }
    }
}

void ScreenStreamHub::Publish(SessionStream& stream, const PendingFrame& pending, const std::int64_t now) {
    auto frame = std::make_shared<std::vector<std::uint8_t>>();
    frame->reserve(pending.totalBytes);
    for (const auto& fragment : pending.fragments) frame->insert(frame->end(), fragment.begin(), fragment.end());

    stream.latest = std::move(frame);
    stream.latestGeneration = ++generation_;
    stream.latestKeyframe = pending.keyframe;
    stream.lastFrameMs = now;

    if (stream.fpsWindowStartMs == 0) {
        stream.fpsWindowStartMs = now;
        stream.fpsFrames = 0;
    }
    ++stream.fpsFrames;
    const auto elapsed = now - stream.fpsWindowStartMs;
    if (elapsed >= 1000) {
        stream.fps = static_cast<double>(stream.fpsFrames) * 1000.0 / static_cast<double>(elapsed);
        stream.fpsWindowStartMs = now;
        stream.fpsFrames = 0;
    }
}

void ScreenStreamHub::PublishH264(SessionStream& stream, const PendingFrame& pending,
                                  const std::uint64_t timestampMs, const std::int64_t now) {
    // Fragments of an older frame can arrive after a newer one was published.
    // Never move the delivered stream backwards; report a discontinuity so the
    // viewer resynchronises on the next keyframe.
    if (stream.h264HighWater != 0 &&
        static_cast<std::uint64_t>(pending.frameId) + 1 <= stream.h264HighWater) {
        stream.h264Discontinuity = true;
        return;
    }

    std::vector<std::uint8_t> annexb;
    annexb.reserve(pending.totalBytes);
    for (const auto& fragment : pending.fragments) annexb.insert(annexb.end(), fragment.begin(), fragment.end());

    // A keyframe normally carries the SPS/PPS inline. Store them so a browser
    // opening the route later can configure its decoder without waiting for the
    // next IDR; a delta frame keeps using the cached configuration.
    net::AvcConfig config;
    if (net::ExtractAvcConfig(annexb, config)) {
        stream.h264Config = std::make_shared<const net::AvcConfig>(std::move(config));
    }
    if (!stream.h264Config) return;

    std::vector<std::uint8_t> sample;
    bool idr = false;
    if (!net::AnnexBToAvc(annexb, sample, idr)) return;

    // Any older frame still pending is incomplete: one or more of its fragments
    // were lost, so this access unit may reference a picture the browser never
    // received.
    for (const auto& [frameId, older] : stream.pendingH264) {
        if (frameId < pending.frameId) {
            stream.h264Discontinuity = true;
            break;
        }
    }

    auto bytes = std::make_shared<const std::vector<std::uint8_t>>(std::move(sample));
    H264Frame frame;
    frame.sessionId = stream.info.id;
    frame.generation = ++h264Generation_;
    frame.frameId = pending.frameId;
    frame.timestampMs = timestampMs;
    frame.keyframe = pending.keyframe || idr;
    frame.sequence = ++stream.h264Sequence;
    frame.discontinuity = stream.h264Discontinuity;
    frame.sample = std::move(bytes);

    stream.h264Discontinuity = false;
    stream.h264HighWater = static_cast<std::uint64_t>(pending.frameId) + 1;
    stream.h264Bytes += frame.sample->size();
    stream.h264Frames.push_back(std::move(frame));
    stream.lastH264Ms = now;
    if (stream.h264Frames.back().keyframe) stream.keyframeRequested = false;

    // Keep latency bounded: a slow HTTP writer skips ahead instead of letting
    // the hub accumulate megabytes of stale screen. The skipped frames are
    // detected per viewer through `sequence`.
    while (stream.h264Frames.size() > kMaxQueuedH264Frames ||
           (stream.h264Bytes > kMaxQueuedH264Bytes && stream.h264Frames.size() > 1)) {
        stream.h264Bytes -= stream.h264Frames.front().sample->size();
        stream.h264Frames.pop_front();
    }

    // Frames older than the one just published can never be delivered now.
    for (auto it = stream.pendingH264.begin(); it != stream.pendingH264.end();) {
        if (it->second.frameId <= pending.frameId) it = stream.pendingH264.erase(it);
        else ++it;
    }
}

void ScreenStreamHub::PushFragment(const protocol::MediaHeader& header, const std::span<const std::uint8_t> payload) {
    if (header.type != protocol::MediaType::Video || payload.empty()) return;
    if (header.fragmentCount == 0 || header.fragmentCount > protocol::kMaxVideoFragments ||
        header.fragmentIndex >= header.fragmentCount) return;
    // H.264 is assembled in its own map and only ever leaves through the
    // /stream.h264 route. It must never reach LatestFrame or /stream.mjpeg.
    if (header.IsH264()) {
        PushH264Fragment(header, payload);
        return;
    }

    std::lock_guard lock(mutex_);
    const auto streamIt = streams_.find(header.sessionId);
    if (streamIt == streams_.end() || !streamIt->second.info.sharing) return;
    auto& stream = streamIt->second;

    const auto now = NowMilliseconds();
    ExpirePending(stream, now);

    auto pendingIt = stream.pending.find(header.frameId);
    if (pendingIt == stream.pending.end()) {
        // Bound partial memory: four in-flight frames per participant is more
        // than the client ever keeps, and the oldest is dropped first.
        while (stream.pending.size() >= kMaxPendingFramesPerSession) {
            auto oldest = stream.pending.begin();
            for (auto candidate = stream.pending.begin(); candidate != stream.pending.end(); ++candidate) {
                if (candidate->first < oldest->first) oldest = candidate;
            }
            stream.pending.erase(oldest);
        }
        PendingFrame pending;
        pending.frameId = header.frameId;
        pending.fragmentCount = header.fragmentCount;
        pending.keyframe = header.IsKeyframe();
        pending.firstSeenMs = now;
        pending.fragments.resize(header.fragmentCount);
        pending.received.assign(header.fragmentCount, false);
        pendingIt = stream.pending.emplace(header.frameId, std::move(pending)).first;
    }

    auto& pending = pendingIt->second;
    // Datagrams for the same frame must agree on the fragment count; otherwise
    // a peer could index outside the received map of an in-flight frame.
    if (header.fragmentCount != pending.fragmentCount || header.fragmentIndex >= pending.received.size()) {
        stream.pending.erase(pendingIt);
        return;
    }
    if (pending.received[header.fragmentIndex]) return; // Duplicated datagram.
    pending.received[header.fragmentIndex] = true;
    pending.fragments[header.fragmentIndex].assign(payload.begin(), payload.end());
    pending.totalBytes += payload.size();
    ++pending.receivedCount;

    if (pending.totalBytes > protocol::kMaxVideoFrameBytes) {
        stream.pending.erase(pendingIt);
        return;
    }
    if (pending.receivedCount < pending.fragmentCount) return;

    Publish(stream, pending, now);
    for (auto it = stream.pending.begin(); it != stream.pending.end();) {
        if (it->second.frameId <= header.frameId) it = stream.pending.erase(it);
        else ++it;
    }
    frameReady_.notify_all();
}

void ScreenStreamHub::PushH264Fragment(const protocol::MediaHeader& header,
                                       const std::span<const std::uint8_t> payload) {
    std::lock_guard lock(mutex_);
    const auto streamIt = streams_.find(header.sessionId);
    if (streamIt == streams_.end() || !streamIt->second.info.sharing) return;
    auto& stream = streamIt->second;

    const auto now = NowMilliseconds();
    ExpirePendingH264(stream, now);

    auto pendingIt = stream.pendingH264.find(header.frameId);
    if (pendingIt == stream.pendingH264.end()) {
        while (stream.pendingH264.size() >= kMaxPendingFramesPerSession) {
            auto oldest = stream.pendingH264.begin();
            for (auto candidate = stream.pendingH264.begin(); candidate != stream.pendingH264.end(); ++candidate) {
                if (candidate->first < oldest->first) oldest = candidate;
            }
            stream.h264Discontinuity = true;
            stream.pendingH264.erase(oldest);
        }
        PendingFrame pending;
        pending.frameId = header.frameId;
        pending.fragmentCount = header.fragmentCount;
        pending.keyframe = header.IsKeyframe();
        pending.firstSeenMs = now;
        pending.fragments.resize(header.fragmentCount);
        pending.received.assign(header.fragmentCount, false);
        pendingIt = stream.pendingH264.emplace(header.frameId, std::move(pending)).first;
    }

    auto& pending = pendingIt->second;
    if (header.fragmentCount != pending.fragmentCount || header.fragmentIndex >= pending.received.size()) {
        stream.h264Discontinuity = true;
        stream.pendingH264.erase(pendingIt);
        return;
    }
    if (pending.received[header.fragmentIndex]) return;
    pending.received[header.fragmentIndex] = true;
    pending.fragments[header.fragmentIndex].assign(payload.begin(), payload.end());
    pending.totalBytes += payload.size();
    ++pending.receivedCount;

    if (pending.totalBytes > protocol::kMaxVideoFrameBytes) {
        stream.h264Discontinuity = true;
        stream.pendingH264.erase(pendingIt);
        return;
    }
    if (pending.receivedCount < pending.fragmentCount) return;

    PublishH264(stream, pending, header.timestamp, now);
    h264Ready_.notify_all();
}

std::uint32_t ScreenStreamHub::NewestSessionLocked() const {
    std::uint32_t newest = 0;
    std::int64_t newestSince = -1;
    for (const auto& [id, stream] : streams_) {
        if (!stream.info.sharing || !stream.latest) continue;
        if (stream.sharingSinceMs > newestSince) {
            newest = id;
            newestSince = stream.sharingSinceMs;
        }
    }
    return newest;
}

std::uint32_t ScreenStreamHub::NewestH264SessionLocked() const {
    std::uint32_t newest = 0;
    std::int64_t newestSince = -1;
    for (const auto& [id, stream] : streams_) {
        if (!stream.info.sharing || !stream.h264Config || stream.h264Frames.empty()) continue;
        if (stream.sharingSinceMs > newestSince) {
            newest = id;
            newestSince = stream.sharingSinceMs;
        }
    }
    return newest;
}

StreamFrame ScreenStreamHub::FrameLocked(const SessionStream& stream) const {
    StreamFrame frame;
    frame.sessionId = stream.info.id;
    frame.generation = stream.latestGeneration;
    frame.keyframe = stream.latestKeyframe;
    frame.jpeg = stream.latest;
    return frame;
}

std::vector<StreamInfo> ScreenStreamHub::Streams() const {
    std::lock_guard lock(mutex_);
    const auto now = NowMilliseconds();
    struct Entry {
        std::int64_t sharingSinceMs{};
        StreamInfo info;
    };
    std::vector<Entry> sharing;
    sharing.reserve(streams_.size());
    for (const auto& [id, stream] : streams_) {
        if (!stream.info.sharing) continue;
        StreamInfo info;
        info.id = stream.info.id;
        info.name = stream.info.name;
        info.channelId = stream.info.channelId;
        info.channel = stream.info.channel;
        info.width = stream.info.width;
        info.height = stream.info.height;
        // A stale frame no longer counts as live even if the session is still
        // marked as sharing (for example the sender paused its capture).
        info.fps = (stream.latest && now - stream.lastFrameMs <= 2000) ? stream.fps : 0.0;
        // Only advertise H.264 while access units keep arriving; a static
        // screen still refreshes every 2 s, so 3 s tolerates the normal gap but
        // hides a stream that fell back to JPEG.
        info.h264 = stream.h264Config != nullptr && stream.lastH264Ms > 0 &&
                    now - stream.lastH264Ms <= 3000;
        sharing.push_back({stream.sharingSinceMs, std::move(info)});
    }
    std::sort(sharing.begin(), sharing.end(), [](const Entry& left, const Entry& right) {
        if (left.sharingSinceMs != right.sharingSinceMs) return left.sharingSinceMs > right.sharingSinceMs;
        return left.info.id < right.info.id;
    });

    std::vector<StreamInfo> result;
    result.reserve(sharing.size());
    for (auto& entry : sharing) result.push_back(std::move(entry.info));
    return result;
}

std::optional<StreamFrame> ScreenStreamHub::LatestFrame(const std::uint32_t sessionId) const {
    std::lock_guard lock(mutex_);
    const auto id = sessionId == 0 ? NewestSessionLocked() : sessionId;
    if (id == 0) return std::nullopt;
    const auto it = streams_.find(id);
    if (it == streams_.end() || !it->second.info.sharing || !it->second.latest) return std::nullopt;
    return FrameLocked(it->second);
}

std::optional<StreamFrame> ScreenStreamHub::WaitForFrame(const std::uint32_t sessionId,
                                                        const std::uint64_t lastGeneration,
                                                        const std::chrono::milliseconds timeout) {
    std::unique_lock lock(mutex_);
    const auto ready = [&] {
        const auto id = sessionId == 0 ? NewestSessionLocked() : sessionId;
        if (id == 0) return false;
        const auto it = streams_.find(id);
        if (it == streams_.end() || !it->second.info.sharing || !it->second.latest) return false;
        return it->second.latestGeneration > lastGeneration;
    };
    if (!frameReady_.wait_for(lock, timeout, ready)) return std::nullopt;

    const auto id = sessionId == 0 ? NewestSessionLocked() : sessionId;
    if (id == 0) return std::nullopt;
    const auto it = streams_.find(id);
    if (it == streams_.end() || !it->second.latest) return std::nullopt;
    return FrameLocked(it->second);
}

std::uint32_t ScreenStreamHub::NewestSession() const {
    std::lock_guard lock(mutex_);
    return NewestSessionLocked();
}

std::optional<H264Format> ScreenStreamHub::H264FormatFor(const std::uint32_t sessionId) const {
    std::lock_guard lock(mutex_);
    const auto id = sessionId == 0 ? NewestH264SessionLocked() : sessionId;
    if (id == 0) return std::nullopt;
    const auto it = streams_.find(id);
    if (it == streams_.end() || !it->second.info.sharing) return std::nullopt;
    const auto& stream = it->second;
    if (!stream.h264Config || !stream.h264Config->Valid()) return std::nullopt;

    const auto now = NowMilliseconds();
    H264Format format;
    format.sessionId = stream.info.id;
    format.width = stream.info.width;
    format.height = stream.info.height;
    format.fps = stream.lastH264Ms > 0 && now - stream.lastH264Ms <= 2000 ? stream.fps : 0.0;
    format.codec = stream.h264Config->codec;
    format.avcC = stream.h264Config->avcC;
    return format;
}

std::optional<H264Frame> ScreenStreamHub::WaitForH264Frame(const std::uint32_t sessionId,
                                                           const std::uint64_t lastGeneration,
                                                           const std::chrono::milliseconds timeout) {
    std::unique_lock lock(mutex_);
    const auto ready = [&] {
        const auto id = sessionId == 0 ? NewestH264SessionLocked() : sessionId;
        if (id == 0) return false;
        const auto it = streams_.find(id);
        if (it == streams_.end() || !it->second.info.sharing) return false;
        for (const auto& frame : it->second.h264Frames) {
            if (frame.generation > lastGeneration) return true;
        }
        return false;
    };
    if (!h264Ready_.wait_for(lock, timeout, ready)) return std::nullopt;

    const auto id = sessionId == 0 ? NewestH264SessionLocked() : sessionId;
    if (id == 0) return std::nullopt;
    const auto it = streams_.find(id);
    if (it == streams_.end() || !it->second.info.sharing) return std::nullopt;
    for (const auto& frame : it->second.h264Frames) {
        if (frame.generation > lastGeneration) return frame;
    }
    return std::nullopt;
}

bool ScreenStreamHub::RequestKeyframe(const std::uint32_t sessionId) {
    std::lock_guard lock(mutex_);
    auto id = sessionId == 0 ? NewestH264SessionLocked() : sessionId;
    if (id == 0 && sessionId == 0) id = NewestSessionLocked();
    if (id == 0) return false;
    const auto it = streams_.find(id);
    if (it == streams_.end() || !it->second.info.sharing) return false;
    auto& stream = it->second;
    const auto now = NowMilliseconds();
    if (stream.keyframeRequested) return false;
    if (stream.lastKeyframeRequestMs > 0 &&
        now - stream.lastKeyframeRequestMs < kKeyframeRequestIntervalMs) {
        return false;
    }
    stream.lastKeyframeRequestMs = now;
    stream.keyframeRequested = true;
    return true;
}

bool ScreenStreamHub::TakeKeyframeRequest(const std::uint32_t sessionId) {
    std::lock_guard lock(mutex_);
    const auto it = streams_.find(sessionId);
    if (it == streams_.end() || !it->second.keyframeRequested) return false;
    it->second.keyframeRequested = false;
    return true;
}

void ScreenStreamHub::Clear() {
    std::lock_guard lock(mutex_);
    streams_.clear();
    frameReady_.notify_all();
    h264Ready_.notify_all();
}

} // namespace vibez::server
