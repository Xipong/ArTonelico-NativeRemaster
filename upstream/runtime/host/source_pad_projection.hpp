#pragma once
#include "native_action_state.hpp"
#include "at1_input_events.hpp"
#include <cstdint>

namespace desktop_input {
// Existing source/backend encoding. This is not the native action ABI.
inline std::uint16_t project_source_pad(const ActionSnapshot &actions) {
    auto held = static_cast<std::uint32_t>(actions.down.to_ulong());
    if (actions.pointer_confirm) held |= at1::input::bit(at1::input::Action::confirm);
    if (actions.pointer_cancel) held |= at1::input::bit(at1::input::Action::cancel);
    return at1::input::source_buttons(held);
}
inline std::uint16_t buttons(const keymap::Config &config, const Snapshot &state) {
    return project_source_pad(resolve_actions(config,state));
}
} // namespace desktop_input
