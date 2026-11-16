#pragma once
#include <cstdint>
#include <limits>

// EE/vblank clock, deliberately independent of native presentation frequency.
// The host waits until the returned performance-counter deadline. No sleeping,
// SDL, audio, frame synthesis or guest state belongs in this arithmetic helper.
namespace host_simulation {
class Clock {
public:
    void reset() { armed_ = false; }
    std::uint64_t deadline(std::uint64_t now, std::uint64_t period) {
        // A pause/load/stopped device starts a new epoch, never a catch-up burst.
        // Subtraction is guarded: an early caller must not wrap now-last_.
        const auto max = std::numeric_limits<std::uint64_t>::max();
        if (!armed_ || !period || period > max / 2 ||
            last_ > max - 2 * period ||
            (now >= last_ && now - last_ >= 2 * period)) {
            armed_ = true;
            return last_ = now;
        }
        last_ += period;
        return last_;
    }
private:
    bool armed_ = false;
    std::uint64_t last_ = 0;
};
}
