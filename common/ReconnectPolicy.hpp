#pragma once

#include <algorithm>
#include <random>

namespace vibez {

// Exponential backoff shared by the network reconnect loop and the audio
// watchdog. Centralising it keeps the two paths behaving the same and lets the
// curve be tested without sockets, devices or time.
//
// The jitter is random per instance on purpose: it stops a room full of clients
// from retrying in lockstep after the server comes back. Tests therefore check
// the range, while BaseDelayMs() is a pure function with an exact value.
class ReconnectPolicy {
public:
    explicit ReconnectPolicy(const int initialDelayMs = 500, const int maximumDelayMs = 5000,
                             const int maximumAttempts = 0)
        : initialDelayMs_(std::max(1, initialDelayMs)),
          maximumDelayMs_(std::max(initialDelayMs_, maximumDelayMs)),
          maximumAttempts_(std::max(0, maximumAttempts)),
          random_(0x5649425Au) {}

    // initial, doubled per attempt and clamped to the maximum. Attempt 1 is the
    // first retry, so it always uses the initial delay.
    [[nodiscard]] static int BaseDelayMs(const int attempt, const int initialDelayMs,
                                         const int maximumDelayMs) {
        const int initial = std::max(1, initialDelayMs);
        const int maximum = std::max(initial, maximumDelayMs);
        int delay = initial;
        for (int index = 1; index < std::max(1, attempt); ++index) {
            if (delay >= maximum) return maximum;
            delay = delay > maximum / 2 ? maximum : delay * 2;
        }
        return delay;
    }

    // Delay of the attempt that NextDelayMs() is about to take.
    [[nodiscard]] int BaseDelayMs() const {
        return BaseDelayMs(attempts_ + 1, initialDelayMs_, maximumDelayMs_);
    }

    // Advances the attempt and returns the delay to wait. Zero when the policy
    // is exhausted, which means the caller must stop retrying.
    [[nodiscard]] int NextDelayMs() {
        if (exhausted()) return 0;
        const int base = BaseDelayMs();
        ++attempts_;
        const int jitter = static_cast<int>(random_() % 151U) * base / 1000;
        return base + jitter;
    }

    // Called after a successful connection/restart: the next failure starts
    // from the initial delay again.
    void Reset() { attempts_ = 0; }

    [[nodiscard]] int attempts() const { return attempts_; }
    [[nodiscard]] int maximumAttempts() const { return maximumAttempts_; }
    [[nodiscard]] bool exhausted() const {
        return maximumAttempts_ > 0 && attempts_ >= maximumAttempts_;
    }

private:
    int initialDelayMs_;
    int maximumDelayMs_;
    int maximumAttempts_;
    int attempts_{};
    std::minstd_rand random_;
};

} // namespace vibez
