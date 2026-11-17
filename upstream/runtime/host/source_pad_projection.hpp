#pragma once
#include "native_action_state.hpp"
#include <cstdint>

namespace desktop_input {
// Existing source/backend encoding. This is not the native action ABI.
inline std::uint16_t project_source_pad(const ActionSnapshot &actions) {
    constexpr std::uint16_t masks[] = {1u<<4, 1u<<6, 1u<<7, 1u<<5,
        0,0,0,0,0,0,0,0, 1u<<14, 1u<<13, 1u<<15, 1u<<12,
        1u<<10, 1u<<11, 1u<<8, 1u<<9, 1u<<1, 1u<<2, 1u<<3, 1u<<0};
    std::uint16_t result = 0;
    for (int i = 0; i <= keymap::Select; ++i)
        if (actions.down.test(i)) result |= masks[i];
    if (actions.down.test(keymap::Rage)) result |= (1u<<1) | (1u<<2);
    if (actions.pointer_confirm) result |= 1u<<13;
    if (actions.pointer_cancel) result |= 1u<<14;
    return result;
}
inline std::uint16_t buttons(const keymap::Config &config, const Snapshot &state) {
    return project_source_pad(resolve_actions(config,state));
}
} // namespace desktop_input
