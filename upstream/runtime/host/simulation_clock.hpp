#pragma once
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <limits>

// EE/vblank clock, deliberately independent of native presentation frequency.
// Owns source cadence, bounded audio steering and stalled-device recovery.
// The host supplies observations and waits until the returned deadline; it
// does not select a source period. No SDL, sleeping or presentation state here.
namespace host_simulation {
// Observe the same SDL performance-counter target already chosen for the EE
// wait on a steady-clock timeline. A preempted or stale sample is not timing
// evidence. This function does not change the SDL deadline or perform a wait.
template<class Counter, class ReadSteady>
std::chrono::steady_clock::time_point observe_deadline(std::uint64_t target, std::uint64_t frequency,
                                                       Counter read_counter, ReadSteady read_steady) {
    using namespace std::chrono;
    if (!frequency) return {};
    const auto before = read_steady();
    const std::uint64_t counter = read_counter();
    const auto after = read_steady();
    if (after < before || after - before > microseconds(50)) return {};
    const auto ticks = target < counter ? counter - target : target - counter;
    const auto ns = static_cast<double>(ticks) / static_cast<double>(frequency) * 1'000'000'000.;
    if (ns > 50'000'000.) return {};
    const auto delta = ceil<steady_clock::duration>(nanoseconds(static_cast<std::int64_t>(ns)));
    // Take the late end of the observation bracket so a deadline is never
    // assigned earlier solely because of the cross-counter sampling gap.
    return target < counter ? after - delta : after + delta;
}

class Clock {
public:
    enum class Pacing { steered_clock, audio_device, source_clock };
    static constexpr double audio_target_ms = 90.0;
    static constexpr double audio_ceiling_ms = 3.0 * audio_target_ms;
    static constexpr double audio_timeout_seconds = 1.0;

    // A stopped device retains the source clock until its queue can drain.
    // Menu/load resets discard deadline debt, not that device observation.
    Pacing pacing(bool has_audio, bool requested_audio_pacing, bool audio_full) const noexcept {
        if (has_audio && !requested_audio_pacing && !audio_stalled_) return Pacing::steered_clock;
        if (has_audio && !(audio_stalled_ && audio_full)) return Pacing::audio_device;
        return Pacing::source_clock;
    }
    static constexpr unsigned source_hz(bool pal) noexcept { return pal ? 50u : 60u; }
    static std::uint64_t period(std::uint64_t frequency, bool pal) noexcept {
        return frequency / source_hz(pal);
    }
    static std::uint64_t steered_period(std::uint64_t frequency, bool pal, double queued_ms) noexcept {
        const double steer = std::clamp((queued_ms-audio_target_ms)/audio_target_ms*0.02, -0.01, 0.01);
        return static_cast<std::uint64_t>(static_cast<double>(frequency)/source_hz(pal)*(1.0+steer));
    }
    // Returns true only for the transition that needs a device-stall notice.
    bool audio_wait_finished(double waited_seconds) noexcept {
        const bool stalled = waited_seconds >= audio_timeout_seconds;
        const bool newly_stalled = stalled && !audio_stalled_;
        audio_stalled_ = stalled;
        return newly_stalled;
    }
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
    bool audio_stalled_ = false;
    std::uint64_t last_ = 0;
};
}
