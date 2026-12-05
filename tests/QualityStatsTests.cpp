#include "common/net/QualityStats.hpp"
#include "tests/TestSupport.hpp"

#include <cmath>

namespace {
bool Near(const double value, const double expected, const double tolerance) {
    return std::abs(value - expected) <= tolerance;
}
} // namespace

int main() {
    using vibez::net::AdaptiveBitrate;
    using vibez::net::ReceiveQuality;

    // 100 packets, one silently lost: the gap must be counted as 1% loss.
    ReceiveQuality quality;
    for (std::uint32_t sequence = 1; sequence <= 100; ++sequence) {
        if (sequence == 50) continue;
        const auto arrival = static_cast<std::uint64_t>(sequence - 1) * 10;
        quality.OnPacket(sequence, arrival, arrival, 1000);
    }
    auto sample = quality.Sample(1000);
    CHECK(sample.lost == 1);
    CHECK(sample.received == 99);
    CHECK(Near(sample.lossFraction, 0.01, 0.0001));

    // 99 received packets of 1000 bytes in one second is 792 kbps.
    CHECK(Near(sample.bitrateBps, 792000.0, 5000.0));

    // Jitter: a changing delay makes the RFC 3550 estimator non-zero.
    ReceiveQuality jitter;
    std::uint64_t arrival = 1000;
    for (std::uint32_t sequence = 1; sequence <= 40; ++sequence) {
        const std::uint64_t sender = 1000 + static_cast<std::uint64_t>(sequence) * 20;
        const std::uint64_t delay = (sequence % 2 == 0) ? 60 : 20;
        jitter.OnPacket(sequence, sender, sender + delay, 160);
        arrival = sender + delay;
    }
    const auto jitterSample = jitter.Sample(arrival + 1000);
    CHECK(jitterSample.jitterMs > 0.5);

    // A large sequence jump is a stream restart, not a 100% loss window.
    ReceiveQuality restarted;
    restarted.OnPacket(1, 0, 0, 100);
    restarted.OnPacket(2, 10, 10, 100);
    restarted.OnPacket(5000000, 20, 20, 100);
    const auto restartSample = restarted.Sample(1000);
    CHECK(restartSample.lost <= 1);
    CHECK(restartSample.highestSequence == 5000000);

    AdaptiveBitrate abr(300000.0, 8000000.0, 4000000.0);
    CHECK(Near(abr.TargetBps(), 4000000.0, 1.0));
    abr.OnReport(0.12, 1000);
    CHECK(abr.TargetBps() < 3000000.0);
    const auto afterCut = abr.TargetBps();

    // Healthy ticks move the target back up after the one-second cooldown.
    abr.OnReport(0.0, 2000);
    abr.Tick(1500);
    abr.Tick(3000);
    CHECK(abr.TargetBps() > afterCut);

    // The controller never exceeds the configured ceiling or floor.
    abr.SetTarget(100000000.0);
    CHECK(abr.TargetBps() <= 8000000.0);
    abr.SetTarget(1.0);
    CHECK(abr.TargetBps() >= 300000.0);

    return vibez::test::Finish("Quality stats tests");
}
