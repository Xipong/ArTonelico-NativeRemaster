#pragma once

#include <array>
#include <cstdint>
#include <stdexcept>

namespace ps2::at1_battle_initiative {

class Admission {
public:
    void start(bool allow_interrupt) {
        *this = {};
        interrupt_allowed_ = allow_interrupt;
        // The opening can schedule the same turn as a later Triangle press.
        interrupt_requested_ = allow_interrupt;
    }

    void show_initiative(bool visible) { initiative_visible_ = visible; }
    bool initiative_visible() const { return initiative_visible_; }

    void allow_interrupt(bool enabled) { interrupt_allowed_ = enabled; }
    bool interrupt_allowed() const { return interrupt_allowed_; }
    bool can_request_interrupt() const { return interrupt_allowed_ && !interrupt_requested_; }
    bool interrupt_requested() const { return interrupt_requested_; }
    bool can_admit_interrupt() const { return interrupt_allowed_ && interrupt_requested_; }
    void request_interrupt() { interrupt_requested_ = true; }
    void finish_admission() { interrupt_requested_ = false; }

    void set_song_action(bool active) { song_action_ = active; }
    bool song_action() const { return song_action_; }

    template <typename Stream>
    void state(Stream &stream) {
        stream.tag("batgate");
        std::array<std::uint8_t, 4> saved{
            initiative_visible_, interrupt_allowed_, interrupt_requested_, song_action_
        };
        for (auto &value : saved) stream.pod(value);
        if (stream.loading()) {
            for (auto value : saved)
                if (value > 1) throw std::runtime_error("invalid battle admission checkpoint");
            initiative_visible_ = saved[0];
            interrupt_allowed_ = saved[1];
            interrupt_requested_ = saved[2];
            song_action_ = saved[3];
        }
    }

private:
    bool initiative_visible_{};
    bool interrupt_allowed_{};
    bool interrupt_requested_{};
    bool song_action_{};
};
}
