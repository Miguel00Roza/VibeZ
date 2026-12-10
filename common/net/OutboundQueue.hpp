#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <utility>
#include <vector>

namespace vibez::net {

// Bounded, message-oriented queue shared by the server relay and the client TCP
// tunnel. Messages are already framed control packets. The three lanes let a
// slow peer degrade video without ever stalling control or voice:
//
//  - Control and Audio are never dropped and are inserted ahead of any video
//    that has not started transmitting, so a keyframe request or a voice packet
//    never waits behind a video backlog. They only fail when the queue is
//    beyond the hard limit, which means the peer is gone and the caller must
//    close the session.
//  - Video is dropped oldest-first when the high-water mark is crossed. A
//    message that already started transmitting is always finished, otherwise
//    the peer would see a truncated frame and desync its length-prefixed parser.
//
// The class is intentionally header-only and free of socket/platform code so it
// can be exercised by the Linux tests.
class OutboundQueue {
public:
    enum class Kind { Control, Audio, Video };

    struct Config {
        // Roughly 250 ms of 8 Mbps video. Above this the next video message is
        // dropped instead of extending the latency of what is already queued.
        std::size_t highWaterBytes{256 * 1024};
        // Safety net for a peer that stopped reading entirely. Control/audio
        // beyond this fail the push so the session can be closed.
        std::size_t hardLimitBytes{2 * 1024 * 1024};
        // Protects against a pathological control flood even when the byte
        // budget is not reached (many tiny messages).
        std::size_t maxMessages{8192};
    };

    OutboundQueue() = default;
    explicit OutboundQueue(Config config) : config_(config) {}

    // Returns false only when the peer should be disconnected. A video message
    // dropped under pressure still returns true: losing a frame is expected.
    [[nodiscard]] bool Push(const Kind kind, std::vector<std::uint8_t> bytes) {
        if (bytes.empty()) return true;
        const std::size_t size = bytes.size();

        while (entries_.size() >= config_.maxMessages && DropOldestVideo()) {
        }
        if (entries_.size() >= config_.maxMessages) {
            // No video left to sacrifice. Video itself is expendable, but a
            // control/audio message means the peer is not reading at all.
            if (kind == Kind::Video) {
                droppedBytes_ += size;
                ++droppedMessages_;
                return true;
            }
            return false;
        }

        // Make room for control/audio by sacrificing queued video first. This is
        // what keeps a keyframe request or a voice packet from waiting behind a
        // multi-megabyte backlog.
        while (bytes_ + size > config_.highWaterBytes && DropOldestVideo()) {
        }

        if (bytes_ + size > config_.hardLimitBytes) {
            if (kind == Kind::Video) {
                droppedBytes_ += size;
                ++droppedMessages_;
                return true;
            }
            while (bytes_ + size > config_.hardLimitBytes && DropOldestVideo()) {
            }
            if (bytes_ + size > config_.hardLimitBytes) return false;
        }

        bytes_ += size;
        Insert(kind, std::move(bytes));
        return true;
    }

    // Exposes the next bytes to write without copying. Returns false when the
    // queue is empty.
    [[nodiscard]] bool Front(const std::uint8_t*& data, std::size_t& size) const {
        if (entries_.empty()) return false;
        const Entry& entry = entries_.front();
        data = entry.data.data() + entry.offset;
        size = entry.data.size() - entry.offset;
        return size > 0;
    }

    // Consumes the bytes accepted by the socket. Pops fully written messages.
    void Advance(std::size_t count) {
        if (entries_.empty() || count == 0) return;
        Entry& entry = entries_.front();
        const std::size_t remaining = entry.data.size() - entry.offset;
        const std::size_t consume = (std::min)(count, remaining);
        entry.offset += consume;
        bytes_ -= consume;
        if (entry.offset >= entry.data.size()) entries_.pop_front();
    }

    [[nodiscard]] bool Empty() const { return entries_.empty(); }
    [[nodiscard]] std::size_t Bytes() const { return bytes_; }
    [[nodiscard]] std::size_t MessageCount() const { return entries_.size(); }
    [[nodiscard]] std::size_t DroppedMessages() const { return droppedMessages_; }
    [[nodiscard]] std::size_t DroppedBytes() const { return droppedBytes_; }

    void Clear() {
        entries_.clear();
        bytes_ = 0;
    }

private:
    struct Entry {
        Kind kind{Kind::Control};
        std::vector<std::uint8_t> data;
        std::size_t offset{};
    };

    [[nodiscard]] bool DropOldestVideo() {
        for (auto it = entries_.begin(); it != entries_.end(); ++it) {
            if (it->kind != Kind::Video || it->offset != 0) continue;
            droppedBytes_ += it->data.size();
            bytes_ -= it->data.size();
            ++droppedMessages_;
            entries_.erase(it);
            return true;
        }
        return false;
    }

    // Control/audio jump ahead of video that has not started yet, keeping their
    // own arrival order. A partially transmitted message must stay at the front
    // so the length-prefixed stream on the wire is never reordered.
    void Insert(const Kind kind, std::vector<std::uint8_t> bytes) {
        Entry entry{kind, std::move(bytes), 0};
        if (kind == Kind::Video) {
            entries_.push_back(std::move(entry));
            return;
        }
        auto position = entries_.begin();
        if (position != entries_.end() && position->offset != 0) ++position;
        while (position != entries_.end() && !(position->offset == 0 && position->kind == Kind::Video)) {
            ++position;
        }
        entries_.insert(position, std::move(entry));
    }

    Config config_{};
    std::deque<Entry> entries_;
    std::size_t bytes_{};
    std::size_t droppedMessages_{};
    std::size_t droppedBytes_{};
};

} // namespace vibez::net
