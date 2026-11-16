#include "common/ReconnectPolicy.hpp"

#include "tests/TestSupport.hpp"

namespace {

using vibez::ReconnectPolicy;

void TestBaseCurveDoublesAndClamps() {
    CHECK(ReconnectPolicy::BaseDelayMs(1, 500, 5000) == 500);
    CHECK(ReconnectPolicy::BaseDelayMs(2, 500, 5000) == 1000);
    CHECK(ReconnectPolicy::BaseDelayMs(3, 500, 5000) == 2000);
    CHECK(ReconnectPolicy::BaseDelayMs(4, 500, 5000) == 4000);
    // Everything past the ceiling stays at the ceiling instead of overflowing.
    CHECK(ReconnectPolicy::BaseDelayMs(5, 500, 5000) == 5000);
    CHECK(ReconnectPolicy::BaseDelayMs(64, 500, 5000) == 5000);
}

void TestDegenerateConfigurationIsSanitised() {
    // Zero/negative inputs must not produce a zero delay (a 0 ms retry would
    // spin the CPU through the whole attempt budget).
    CHECK(ReconnectPolicy::BaseDelayMs(1, 0, 0) == 1);
    ReconnectPolicy policy(0, -10);
    CHECK(policy.NextDelayMs() >= 1);
}

void TestJitterStaysInRange() {
    ReconnectPolicy policy(500, 5000);
    const int expected[] = {500, 1000, 2000, 4000, 5000, 5000};
    for (const int base : expected) {
        const int delay = policy.NextDelayMs();
        CHECK(delay >= base);
        CHECK(delay <= base + base * 15 / 100);
    }
    CHECK(policy.attempts() == 6);
}

void TestResetRestartsTheCurve() {
    ReconnectPolicy policy(500, 5000);
    for (int index = 0; index < 4; ++index) (void)policy.NextDelayMs();
    CHECK(policy.attempts() == 4);
    CHECK(policy.BaseDelayMs() == 5000);

    policy.Reset();
    CHECK(policy.attempts() == 0);
    CHECK(policy.BaseDelayMs() == 500);

    const int delay = policy.NextDelayMs();
    CHECK(delay >= 500);
    CHECK(delay <= 575);
}

void TestAttemptBudget() {
    ReconnectPolicy policy(200, 1000, 3);
    CHECK(!policy.exhausted());
    CHECK(policy.NextDelayMs() > 0);
    CHECK(policy.NextDelayMs() > 0);
    CHECK(!policy.exhausted());
    CHECK(policy.NextDelayMs() > 0);
    CHECK(policy.exhausted());
    // No attempts left: the caller must stop, so no delay is suggested.
    CHECK(policy.NextDelayMs() == 0);
    CHECK(policy.attempts() == 3);

    policy.Reset();
    CHECK(!policy.exhausted());
}

void TestUnlimitedPolicyNeverExhausts() {
    ReconnectPolicy policy(100, 400, 0);
    for (int index = 0; index < 100; ++index) CHECK(policy.NextDelayMs() > 0);
    CHECK(!policy.exhausted());
}

} // namespace

int main() {
    TestBaseCurveDoublesAndClamps();
    TestDegenerateConfigurationIsSanitised();
    TestJitterStaysInRange();
    TestResetRestartsTheCurve();
    TestAttemptBudget();
    TestUnlimitedPolicyNeverExhausts();
    return vibez::test::Finish("vibez_reconnect_policy_tests");
}
