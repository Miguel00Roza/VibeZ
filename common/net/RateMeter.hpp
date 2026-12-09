#pragma once

#include <cstdint>

namespace vibez::net {

// Allocation-free rolling rate meter used by the network diagnostics panel and
// the server log. Events are counted as they happen and Take() converts the
// delta since the previous call into per-second rates, so sampling does not
// need to happen at an exact interval.
//
// It is deliberately not thread-safe: each producer owns one instance, or the
// caller guards it. This keeps the media path free of locks and lets the same
// class run on the Linux tests.
class RateMeter {
public:
    struct Sample {
        std::uint64_t events{};
        std::uint64_t bytes{};
        double eventsPerSecond{};
        double bytesPerSecond{};
    };

    void Add(const std::uint64_t bytes = 0) {
        ++events_;
        bytes_ += bytes;
    }

    // Returns the events/bytes observed since the previous Take() and advances
    // the sampling window. Calling it twice at the same millisecond yields a
    // zero rate for the second call instead of dividing by zero.
    [[nodiscard]] Sample Take(const std::uint64_t nowMs) {
        Sample sample;
        sample.events = events_ - lastEvents_;
        sample.bytes = bytes_ - lastBytes_;
        if (nowMs > lastMs_) {
            const double seconds = static_cast<double>(nowMs - lastMs_) / 1000.0;
            sample.eventsPerSecond = static_cast<double>(sample.events) / seconds;
            sample.bytesPerSecond = static_cast<double>(sample.bytes) / seconds;
        }
        lastEvents_ = events_;
        lastBytes_ = bytes_;
        lastMs_ = nowMs;
        return sample;
    }

    [[nodiscard]] std::uint64_t Events() const { return events_; }
    [[nodiscard]] std::uint64_t Bytes() const { return bytes_; }

    void Reset() {
        events_ = 0;
        bytes_ = 0;
        lastEvents_ = 0;
        lastBytes_ = 0;
        lastMs_ = 0;
    }

private:
    std::uint64_t events_{};
    std::uint64_t bytes_{};
    std::uint64_t lastEvents_{};
    std::uint64_t lastBytes_{};
    std::uint64_t lastMs_{};
};

} // namespace vibez::net
