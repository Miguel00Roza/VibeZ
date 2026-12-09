#include "common/net/TokenBucketPacer.hpp"
#include "tests/TestSupport.hpp"

namespace {
using vibez::net::TokenBucketPacer;
}

int main() {
    // The first Reserve() exposes a full burst, so an encoder can emit a
    // keyframe immediately instead of waiting for a whole second of credit.
    {
        TokenBucketPacer pacer;
        pacer.Configure(4000000.0); // 4 Mbps, 50 ms burst = 200000 bits
        CHECK(pacer.Reserve(100000.0, 0) == 0);
        CHECK(pacer.Tokens() < 200000.0);
        // A frame larger than the remaining credit reports a wait and consumes
        // nothing.
        const double before = pacer.Tokens();
        const auto wait = pacer.Reserve(500000.0, 0);
        CHECK(wait > 0);
        CHECK(pacer.Tokens() == before);
    }

    // At 1 Mbps, 10000 bits take 10 ms. A second 10000-bit reserve at the same
    // instant must wait for the bucket to refill.
    {
        TokenBucketPacer pacer;
        pacer.Configure(1000000.0, 10000.0);
        CHECK(pacer.Reserve(10000.0, 0) == 0);
        const auto wait = pacer.Reserve(10000.0, 0);
        CHECK(wait >= 10000 && wait <= 10001);
        // Half the wait is not enough; the caller retries.
        CHECK(pacer.Reserve(10000.0, wait / 2) > 0);
        // At the reported deadline the credit is there and the reserve succeeds.
        CHECK(pacer.Reserve(10000.0, wait) == 0);
    }

    // Refill is capped at the burst size, so an idle sender cannot accumulate
    // an unbounded credit that would later flood the link.
    {
        TokenBucketPacer pacer;
        pacer.Configure(1000000.0, 50000.0);
        CHECK(pacer.Reserve(50000.0, 0) == 0);
        CHECK(pacer.Reserve(50000.0, 1000000) == 0);
        CHECK(pacer.Tokens() <= 50000.0 + 0.001);
    }

    // Changing the rate keeps the burst proportional and never leaves tokens
    // above the new capacity.
    {
        TokenBucketPacer pacer;
        pacer.Configure(4000000.0);
        CHECK(pacer.BurstBits() == 200000.0);
        CHECK(pacer.Reserve(200000.0, 0) == 0);
        pacer.Configure(400000.0);
        CHECK(pacer.BurstBits() == 20000.0);
        CHECK(pacer.Tokens() <= 20000.0);
    }

    // A fragment bigger than the configured burst is still reservable: the
    // bucket grows to fit, avoiding a deadlock on a huge keyframe fragment.
    {
        TokenBucketPacer pacer;
        pacer.Configure(1000000.0, 1000.0);
        CHECK(pacer.Reserve(8000.0, 0) == 0);
    }

    // Zero-bit reservations are no-ops, and Reset restores the initial burst.
    {
        TokenBucketPacer pacer;
        pacer.Configure(1000000.0, 20000.0);
        CHECK(pacer.Reserve(0.0, 0) == 0);
        CHECK(pacer.Tokens() == 0.0);
        pacer.Reset();
        CHECK(pacer.Reserve(20000.0, 5000) == 0);
    }

    return vibez::test::Finish("token bucket pacer tests");
}
