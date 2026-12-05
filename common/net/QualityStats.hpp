#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace vibez::net {

// One reporting window of a received RTP-like stream. `lossFraction` is
// computed from the sequence gap, `jitterMs` follows the RFC 3550 estimator and
// `bitrateBps` is measured from the payload bytes in the window.
struct QualitySample {
    double lossFraction{};
    double jitterMs{};
    double bitrateBps{};
    std::uint64_t received{};
    std::uint64_t lost{};
    std::uint32_t highestSequence{};
};

// Per-sender, per-stream receive statistics. It is intentionally allocation
// free: media callbacks run on the network thread and must never block.
class ReceiveQuality {
public:
    static constexpr std::uint32_t kSeenWindow = 4096;

    void OnPacket(std::uint32_t sequence, std::uint64_t senderTimestampMs,
                  std::uint64_t arrivalMs, std::size_t bytes) {
        if (!started_) {
            started_ = true;
            highest_ = sequence;
            receivedTotal_ = 1;
            expectedTotal_ = 1;
            bytesTotal_ = bytes;
            seen_.fill(sequence);
            lastSampleMs_ = arrivalMs;
            lastBytes_ = 0;
            lastTransit_ = static_cast<double>(arrivalMs) - static_cast<double>(senderTimestampMs);
            hasTransit_ = true;
            return;
        }

        const auto diff = static_cast<std::int32_t>(sequence - highest_);
        if (diff > 0) {
            if (diff > static_cast<std::int32_t>(kSeenWindow * 8)) {
                // A jump this large is a restart, not loss: reset the window so
                // a reconnecting sender does not report a fake 100% loss.
                Restart(sequence, senderTimestampMs, arrivalMs);
                bytesTotal_ += bytes;
                return;
            }
            expectedTotal_ += static_cast<std::uint64_t>(diff);
            highest_ = sequence;
            receivedTotal_ += 1;
        } else {
            // Duplicates and reordered packets count as received only once.
            auto& slot = seen_[sequence % kSeenWindow];
            if (slot == sequence) return;
            slot = sequence;
            receivedTotal_ += 1;
            if (static_cast<std::int32_t>(highest_ - sequence) <= static_cast<std::int32_t>(kSeenWindow)) {
                // Already included in expectedTotal_ when highest advanced.
            } else {
                // Very old packet outside the window: fall back to a simple
                // received count without distorting the expected range.
            }
        }

        bytesTotal_ += bytes;

        const double transit = static_cast<double>(arrivalMs) - static_cast<double>(senderTimestampMs);
        if (hasTransit_) {
            const double d = std::abs(transit - lastTransit_);
            jitter_ += (d - jitter_) / 16.0;
        } else {
            hasTransit_ = true;
        }
        lastTransit_ = transit;
    }

    // Ends the current reporting window. Call roughly once per second.
    [[nodiscard]] QualitySample Sample(const std::uint64_t nowMs) {
        QualitySample sample;
        sample.highestSequence = highest_;

        const auto received = receivedTotal_;
        const auto expected = expectedTotal_;
        const auto deltaReceived = received - lastReceived_;
        const auto deltaExpected = expected - lastExpected_;
        lastReceived_ = received;
        lastExpected_ = expected;

        sample.received = deltaReceived;
        sample.lost = deltaExpected > deltaReceived ? deltaExpected - deltaReceived : 0;
        sample.lossFraction = deltaExpected == 0
                                  ? 0.0
                                  : static_cast<double>(sample.lost) / static_cast<double>(deltaExpected);

        const auto deltaBytes = bytesTotal_ - lastBytes_;
        const auto deltaMs = nowMs > lastSampleMs_ ? nowMs - lastSampleMs_ : 0;
        sample.bitrateBps = deltaMs == 0 ? 0.0
                                         : static_cast<double>(deltaBytes) * 8.0 * 1000.0 / static_cast<double>(deltaMs);
        sample.jitterMs = jitter_;

        lastBytes_ = bytesTotal_;
        lastSampleMs_ = nowMs;
        return sample;
    }

    [[nodiscard]] bool Started() const noexcept { return started_; }
    [[nodiscard]] std::uint32_t HighestSequence() const noexcept { return highest_; }
    [[nodiscard]] double JitterMs() const noexcept { return jitter_; }

private:
    void Restart(const std::uint32_t sequence, const std::uint64_t /*senderTimestampMs*/,
                 const std::uint64_t arrivalMs) {
        highest_ = sequence;
        receivedTotal_ = 1;
        expectedTotal_ = 1;
        lastReceived_ = 0;
        lastExpected_ = 0;
        bytesTotal_ = 0;
        lastBytes_ = 0;
        lastSampleMs_ = arrivalMs;
        jitter_ = 0.0;
        hasTransit_ = false;
        seen_.fill(sequence);
    }

    bool started_{};
    bool hasTransit_{};
    std::uint32_t highest_{};
    std::uint64_t receivedTotal_{};
    std::uint64_t expectedTotal_{};
    std::uint64_t lastReceived_{};
    std::uint64_t lastExpected_{};
    std::uint64_t bytesTotal_{};
    std::uint64_t lastBytes_{};
    std::uint64_t lastSampleMs_{};
    double jitter_{};
    double lastTransit_{};
    std::array<std::uint32_t, kSeenWindow> seen_{};
};

// AIMD bitrate controller. Loss above a hard threshold cuts aggressively, mild
// loss trims a little, and a healthy stream grows by a few percent per second.
// The one-second cooldown after a cut prevents the "sawtooth" from immediately
// cancelling the reaction to a loss burst.
class AdaptiveBitrate {
public:
    AdaptiveBitrate(const double minimumBps, const double maximumBps, const double startBps)
        : minimum_(minimumBps), maximum_(maximumBps), target_(Clamp(startBps)) {}

    void OnReport(const double lossFraction, const std::uint64_t nowMs) {
        if (lossFraction >= 0.08) {
            SetTarget(target_ * 0.65);
            healthy_ = false;
            lastDecreaseMs_ = nowMs;
        } else if (lossFraction >= 0.02) {
            SetTarget(target_ * 0.85);
            healthy_ = false;
            lastDecreaseMs_ = nowMs;
        } else {
            healthy_ = true;
        }
    }

    // Grows the target while the stream stays healthy. Safe to call often.
    void Tick(const std::uint64_t nowMs) {
        if (lastTickMs_ == 0) {
            lastTickMs_ = nowMs;
            return;
        }
        const auto elapsed = nowMs > lastTickMs_ ? nowMs - lastTickMs_ : 0;
        if (elapsed < 200) return;
        lastTickMs_ = nowMs;
        if (!healthy_ || nowMs < lastDecreaseMs_ + 1000 || target_ >= maximum_) return;
        const double growth = 0.05 * static_cast<double>(elapsed) / 1000.0;
        SetTarget(target_ * (1.0 + growth));
    }

    // Updates the operating range (for example when the user changes the
    // desired bitrate in the sharing dialog) and re-clamps the current target.
    void SetBounds(const double minimumBps, const double maximumBps) {
        minimum_ = minimumBps > 1.0 ? minimumBps : 1.0;
        maximum_ = maximumBps > minimum_ ? maximumBps : minimum_;
        target_ = Clamp(target_);
    }

    void SetTarget(const double bps) { target_ = Clamp(bps); }
    [[nodiscard]] double TargetBps() const noexcept { return target_; }
    [[nodiscard]] double MinimumBps() const noexcept { return minimum_; }
    [[nodiscard]] double MaximumBps() const noexcept { return maximum_; }

private:
    [[nodiscard]] double Clamp(const double value) const noexcept {
        return std::clamp(value, minimum_, maximum_);
    }

    double minimum_{};
    double maximum_{};
    double target_{};
    bool healthy_{true};
    std::uint64_t lastTickMs_{};
    std::uint64_t lastDecreaseMs_{};
};

} // namespace vibez::net
