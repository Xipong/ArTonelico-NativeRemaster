#pragma once

#include "native_button_state.hpp"
#include <array>
#include <cstdint>

namespace at1_host_input {
// SDL may deliver both edges of a short press before the next game frame.
// Keep the same frame lifetime as keyboard buttons instead of losing that
// press when SDL_GameControllerGetButton already reports its released state.
// The caller owns the device identity, physical release gate and Select chord.
class ControllerButtons {
public:
    void event(std::uint16_t mask, bool down, bool allowed) {
        for (unsigned bit = 0; bit < buttons_.size(); ++bit) {
            if (!(mask & (1u << bit))) continue;
            if (down) buttons_[bit].press(allowed);
            else buttons_[bit].release();
        }
    }
    std::uint16_t sample(std::uint16_t physical, std::uint64_t frame, bool allowed) {
        std::uint16_t pressed = 0;
        for (unsigned bit = 0; bit < buttons_.size(); ++bit) {
            auto &button = buttons_[bit];
            if (physical & (1u << bit)) button.press(allowed);
            else button.release();
            if (!allowed) button.suppress();
            if (button.sample(frame)) pressed |= std::uint16_t(1u << bit);
        }
        return pressed;
    }
    void suppress() { for (auto &button : buttons_) button.suppress(); }
    void reset() { buttons_ = {}; }
private:
    std::array<desktop_input::ButtonState, 16> buttons_{};
};
} // namespace at1_host_input
