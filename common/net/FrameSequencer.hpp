#pragma once

#include <cstdint>
#include <iterator>
#include <unordered_map>

namespace vibez::net {

// Keeps the reassembled video frames of each sender/stream in delivery order
// and tracks reference-chain gaps.
//
// A sender numbers every video frame from one counter, but it interleaves the
// H.264 stream with a lower-rate JPEG companion and the server filters each
// codec per recipient. A viewer therefore sees a monotonic but sparse id
// sequence, so a jump in ids is normal and must not be treated as loss. This
// class orders frames per (sender, codec) instead, drops duplicates and late
// frames, and records a gap only when reassembly actually discarded a frame.
class FrameSequencer {
public:
    enum class Verdict {
        Deliver,
        Stale, // same or older than the last delivered frame for this stream
    };

    // `codec` is the caller's codec class (VideoCodec value in this project).
    Verdict Next(const std::uint32_t senderId, const std::uint8_t codec, const std::uint32_t frameId) {
        auto& state = states_[Key(senderId, codec)];
        if (!state.started) {
            state.started = true;
            state.last = frameId;
            return Verdict::Deliver;
        }
        // Signed difference handles wrap-around: a frame that is not strictly
        // ahead of the last one is late or duplicated.
        const auto delta = static_cast<std::int32_t>(frameId - state.last);
        if (delta <= 0) return Verdict::Stale;
        state.last = frameId;
        return Verdict::Deliver;
    }

    // A frame of this stream was lost before delivery: the next delivered frame
    // continues after a hole and breaks a predictive codec's reference chain.
    void MarkGap(const std::uint32_t senderId, const std::uint8_t codec) {
        gaps_[Key(senderId, codec)] = true;
    }

    // Consumes and clears the pending gap flag for this stream.
    bool TakeGap(const std::uint32_t senderId, const std::uint8_t codec) {
        const auto it = gaps_.find(Key(senderId, codec));
        if (it == gaps_.end() || !it->second) return false;
        it->second = false;
        return true;
    }

    // Forgets every stream of a sender (it left the channel) or all senders
    // (new session), so a fresh id space does not inherit an old high-water mark.
    void Forget(const std::uint32_t senderId) {
        const auto prefix = static_cast<std::uint64_t>(senderId) << 8;
        for (auto it = states_.begin(); it != states_.end();) {
            it = (it->first & ~std::uint64_t{0xFF}) == prefix ? states_.erase(it) : std::next(it);
        }
        for (auto it = gaps_.begin(); it != gaps_.end();) {
            it = (it->first & ~std::uint64_t{0xFF}) == prefix ? gaps_.erase(it) : std::next(it);
        }
    }
    void Reset() {
        states_.clear();
        gaps_.clear();
    }

private:
    static std::uint64_t Key(const std::uint32_t senderId, const std::uint8_t codec) {
        return (static_cast<std::uint64_t>(senderId) << 8) | codec;
    }

    struct State {
        std::uint32_t last{};
        bool started{};
    };
    std::unordered_map<std::uint64_t, State> states_;
    std::unordered_map<std::uint64_t, bool> gaps_;
};

} // namespace vibez::net
