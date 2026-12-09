#pragma once

#include <algorithm>
#include <cstdint>

namespace vibez::net {

// Token bucket used to pace screen video. A strict per-fragment schedule makes
// every keyframe wait for the whole preceding frame; the bucket allows a small
// burst (a keyframe, or a frame after an idle tick) while keeping the long-term
// rate at the target, so latency stays bounded without starving the encoder.
//
// The class is pure logic with an explicit microsecond clock, so the pacer can
// be unit-tested on Linux and driven by steady_clock in the media thread.
class TokenBucketPacer {
public:
    // Sustained rate. `burstBits` defaults to 50 ms of that rate, which is
    // enough for a keyframe burst without letting a backlog build up.
    void Configure(const double bitsPerSecond, const double burstBits = 0.0) {
        rate_ = bitsPerSecond > 1.0 ? bitsPerSecond : 1.0;
        double target = burstBits > 1.0 ? burstBits : rate_ * 0.05;
        // A single fragment must always be reservable or the caller would wait
        // forever for a bucket that can never fill up to its size.
        if (target < 1.0) target = 1.0;
        if (target != burst_) {
            burst_ = target;
            tokens_ = std::min(tokens_, burst_);
        }
    }

    // Refills up to `nowMicros` and, when enough credit exists, consumes `bits`
    // and returns 0. Otherwise returns the microseconds the caller must wait
    // before retrying; nothing is consumed until a later call succeeds.
    [[nodiscard]] std::uint64_t Reserve(const double bits, const std::uint64_t nowMicros) {
        if (bits <= 0.0) return 0;
        if (bits > burst_) burst_ = bits;

        if (!started_) {
            started_ = true;
            lastMicros_ = nowMicros;
            tokens_ = burst_;
        } else if (nowMicros > lastMicros_) {
            const double elapsedSeconds = static_cast<double>(nowMicros - lastMicros_) / 1000000.0;
            tokens_ = std::min(burst_, tokens_ + elapsedSeconds * rate_);
            lastMicros_ = nowMicros;
        }

        if (bits <= tokens_) {
            tokens_ -= bits;
            return 0;
        }
        const double missing = bits - tokens_;
        return static_cast<std::uint64_t>(missing / rate_ * 1000000.0) + 1;
    }

    void Reset() {
        started_ = false;
        tokens_ = 0.0;
        lastMicros_ = 0;
    }

    [[nodiscard]] double Rate() const { return rate_; }
    [[nodiscard]] double BurstBits() const { return burst_; }
    [[nodiscard]] double Tokens() const { return tokens_; }

private:
    double rate_{4000000.0};
    double burst_{200000.0};
    double tokens_{};
    std::uint64_t lastMicros_{};
    bool started_{};
};

} // namespace vibez::net
