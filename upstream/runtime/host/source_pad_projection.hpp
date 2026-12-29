#pragma once
#include "native_action_state.hpp"
#include "at1_input_events.hpp"
#include <cstdint>

namespace desktop_input {
// Existing source/backend encoding. This is not the native action ABI.
inline std::uint16_t project_source_pad(const ActionSnapshot &actions) {
    auto down = actions.down;
    if (actions.pointer_confirm) down.set(keymap::Circle);
    if (actions.pointer_cancel) down.set(keymap::Cross);
    return keymap::pad_buttons(down);
}
} // namespace desktop_input
