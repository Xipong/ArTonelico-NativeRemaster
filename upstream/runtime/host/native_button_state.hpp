#pragma once
#include <cstdint>

namespace desktop_input {
// One native button's polling/frame lifecycle. Device ownership and semantic
// validation belong to the caller, not to this value component.
class ButtonState {
public:
    bool held() const { return held_; }
    bool active() const { return held_ && !blocked_; }
    bool pulse() const { return pulse_; }
    std::uint64_t generation() const { return generation_; }
    void reset() { *this = {}; }
    void suppress() { blocked_ = held_; pulse_ = presented_ = false; }
    void press(bool allowed) {
        if (held_) return;
        held_ = true;
        blocked_ = !allowed;
        if (allowed) { pulse_ = true; presented_ = false; }
    }
    void release() { held_ = blocked_ = false; }
    void tap(std::uint64_t generation = 0) {
        pulse_ = true; presented_ = false; generation_ = generation;
    }
    bool sample(std::uint64_t frame) {
        if (pulse_ && !presented_) { presented_ = true; frame_ = frame; }
        else if (pulse_ && frame_ != frame) pulse_ = presented_ = false;
        return !blocked_ && (held_ || pulse_);
    }
private:
    bool held_{}, pulse_{}, presented_{}, blocked_{};
    std::uint64_t frame_{}, generation_{};
};
} // namespace desktop_input
