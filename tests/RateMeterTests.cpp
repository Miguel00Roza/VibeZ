#include "common/net/RateMeter.hpp"
#include "tests/TestSupport.hpp"

#include <cmath>

namespace {
bool Near(const double value, const double expected, const double tolerance) {
    return std::abs(value - expected) <= tolerance;
}
} // namespace

int main() {
    using vibez::net::RateMeter;

    // No elapsed time produces no rate, even when events were already counted.
    {
        RateMeter meter;
        meter.Add(100);
        const auto sample = meter.Take(0);
        CHECK(sample.events == 1);
        CHECK(sample.bytes == 100);
        CHECK(sample.eventsPerSecond == 0.0);
        CHECK(sample.bytesPerSecond == 0.0);
        CHECK(meter.Events() == 1);
        CHECK(meter.Bytes() == 100);
    }

    // Whole-second windows convert counts to per-second rates.
    {
        RateMeter meter;
        for (int i = 0; i < 24; ++i) meter.Add(1000);
        const auto sample = meter.Take(1000);
        CHECK(sample.events == 24);
        CHECK(sample.bytes == 24000);
        CHECK(Near(sample.eventsPerSecond, 24.0, 0.0001));
        CHECK(Near(sample.bytesPerSecond, 24000.0, 0.0001));

        // A second window only reports the events added after the last Take().
        meter.Add(500);
        const auto second = meter.Take(2000);
        CHECK(second.events == 1);
        CHECK(second.bytes == 500);
        CHECK(Near(second.eventsPerSecond, 1.0, 0.0001));
        CHECK(Near(second.bytesPerSecond, 500.0, 0.0001));
    }

    // Rates are normalized to the actual elapsed time, so irregular sampling
    // does not inflate or deflate the result.
    {
        RateMeter meter;
        for (int i = 0; i < 5; ++i) meter.Add(200);
        const auto sample = meter.Take(250);
        CHECK(Near(sample.eventsPerSecond, 20.0, 0.0001));
        CHECK(Near(sample.bytesPerSecond, 4000.0, 0.0001));
    }

    // Take() twice without new events reports zero for the empty window.
    {
        RateMeter meter;
        meter.Add(10);
        (void)meter.Take(1000);
        const auto empty = meter.Take(2000);
        CHECK(empty.events == 0);
        CHECK(empty.bytes == 0);
        CHECK(empty.eventsPerSecond == 0.0);
        CHECK(empty.bytesPerSecond == 0.0);
    }

    // Reset clears both totals and the sampling window.
    {
        RateMeter meter;
        meter.Add(7);
        (void)meter.Take(1000);
        meter.Reset();
        CHECK(meter.Events() == 0);
        CHECK(meter.Bytes() == 0);
        meter.Add(3);
        const auto sample = meter.Take(1000);
        CHECK(sample.events == 1);
        CHECK(sample.bytes == 3);
        CHECK(Near(sample.eventsPerSecond, 1.0, 0.0001));
    }

    return vibez::test::Finish("rate meter tests");
}
