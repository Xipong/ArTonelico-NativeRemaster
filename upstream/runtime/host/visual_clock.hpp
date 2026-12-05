#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>

namespace host_presentation {

// Rendering observes the simulation clock. It cannot advance EE, acknowledge
// a game tick, reserve a source-image turn, or accumulate a presentation debt.
// One tick of owner history supplies the two known keys of nonprocedural
// movement. Authored clips are evaluated at that same absolute game time.
class VisualClock {
public:
    using Clock = std::chrono::steady_clock;
    struct Sample {
        std::uint64_t epoch{};
        std::int64_t time_ns{-1};
        explicit operator bool() const noexcept { return epoch && time_ns >= 0; }
        bool operator==(const Sample &) const = default;
    };

    void reset() noexcept { *this = {}; }

    void publish(std::uint64_t epoch, std::int64_t game_ns, std::int64_t host_ns,
                 std::int64_t period_ns) noexcept {
        if (!epoch || game_ns < 0 || host_ns <= 0 || period_ns <= 0) return;
        if (epoch_ != epoch) {
            last_ = {};
            epoch_ = epoch;
        } else {
            if (game_ns < source_ns_) return; // stale queue message
            if (game_ns == source_ns_ && period_ns == period_ns_) return;
            const auto game_delta = game_ns - source_ns_;
            const auto host_delta = host_ns - host_ns_;
            // Regular 60 Hz observations can have a jittery host anchor
            // (producer wake-up, audio pacing, queue handoff). Correct phase
            // gradually rather than skipping/holding several 240 Hz samples
            // every time the source publishes. A real stall or cadence change
            // still reanchors immediately; no additional history is required.
            if (running_ && period_ns == period_ns_ &&
                game_delta >= period_ns / 2 && game_delta - period_ns <= period_ns / 2 &&
                host_delta >= 0 && host_delta - period_ns <= period_ns &&
                host_ns_ <= INT64_MAX - game_delta) {
                const auto predicted = host_ns_ + game_delta;
                const auto max_adjust = std::max<std::int64_t>(1,period_ns / 32);
                host_ns = predicted + std::clamp(host_ns - predicted,-max_adjust,max_adjust);
            }
        }
        source_ns_ = game_ns;
        host_ns_ = host_ns;
        period_ns_ = period_ns;
    }

    Sample sample(Clock::time_point now = Clock::now(), bool continuous = true) noexcept {
        if (!epoch_) return {};
        if (!running_ && last_) return last_;
        const auto host = std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count();
        // A stopped producer never makes the display invent future gameplay.
        // A future-paced publication still uses its actual simulation edge.
        const auto elapsed = std::clamp(host - host_ns_, -period_ns_, period_ns_);
        const auto behind = continuous ? period_ns_ - elapsed : 0;
        const auto candidate = source_ns_ - std::min(source_ns_, behind);
        last_ = {epoch_, std::max(candidate, last_.time_ns)};
        return last_;
    }

    void running(bool value, Clock::time_point now = Clock::now()) noexcept {
        if (value == running_) return;
        if (!value) sample(now);
        running_ = value;
    }

    std::int64_t history_ns() const noexcept { return period_ns_; }
    bool available() const noexcept { return epoch_ != 0; }

private:
    std::uint64_t epoch_{};
    std::int64_t source_ns_{}, host_ns_{}, period_ns_{};
    Sample last_{};
    bool running_{true};
};

} // namespace host_presentation
