#pragma once
#include <cstdint>

namespace at1::input {
// Deferred Select belongs to one physical controller lifetime. This core takes
// values and a monotonic wrapping millisecond clock; it never polls SDL or RAM.
class SelectGate {
public:
    bool poll(bool select, bool start, std::uint32_t now) {
        bool held = false;
        if (select) {
            if (!down_) {
                since_ = now; down_ = true; reported_ = false;
                tapping_ = false; // a new physical press ends the previous tap
            }
            if (start) combo_ = true;
            held = !combo_ && std::uint32_t(now - since_) >= 300;
            reported_ |= held;
        } else {
            if (down_ && !combo_ && !reported_) { tap_at_ = now; tapping_ = true; }
            down_ = combo_ = reported_ = false;
        }
        if (tapping_ && std::uint32_t(now - tap_at_) >= 80) tapping_ = false;
        if (combo_) tapping_ = false;
        return held || tapping_;
    }
    void reset() { *this = {}; }
private:
    std::uint32_t since_{}, tap_at_{};
    bool down_{}, combo_{}, tapping_{}, reported_{};
};

// A host menu/focus transition owns all pending actions until physical controls
// are released. A Select still in its 300 ms delay is not a neutral controller.
// The first neutral sample retires the block and is itself delivered as neutral.
class PortGate {
public:
    bool blocked() const noexcept { return blocked_; }
    void suspend() noexcept { blocked_ = true; select_.reset(); }
    void reset_select() noexcept { select_.reset(); }
    bool select(bool down, bool start, std::uint32_t now, bool game_allowed) {
        if (!game_allowed || blocked_) { select_.reset(); return false; }
        return select_.poll(down, start, now);
    }
    bool deliver(bool game_allowed, bool controls_neutral, bool physical_select) noexcept {
        if (!game_allowed) { suspend(); return false; }
        if (!blocked_) return true;
        if (controls_neutral && !physical_select) blocked_ = false;
        return false;
    }
private:
    SelectGate select_;
    bool blocked_{};
};
}
