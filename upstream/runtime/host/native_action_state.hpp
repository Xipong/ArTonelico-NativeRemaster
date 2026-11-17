#pragma once
#include "keymap.hpp"
#include <bitset>

namespace desktop_input {
constexpr int kPointerConfirm = 1020, kPointerCancel = 1021, kInputCount = 1024;
using Snapshot = std::bitset<kInputCount>;

inline bool action_down(const keymap::Config &config, const Snapshot &state, int action) {
    for (int input : config.inputs[action])
        if (input > 0 && input < kInputCount && state.test(input)) return true;
    return false;
}
// Resolved native actions and semantic pointer intents, not backend pad bits.
struct ActionSnapshot {
    std::bitset<keymap::ActionCount> down{};
    bool pointer_confirm{}, pointer_cancel{};
};
inline ActionSnapshot resolve_actions(const keymap::Config &config, const Snapshot &state) {
    ActionSnapshot actions;
    for (int action=0;action<keymap::ActionCount;++action)
        actions.down.set(action,action_down(config,state,action));
    actions.pointer_confirm=state.test(kPointerConfirm);
    actions.pointer_cancel=state.test(kPointerCancel);
    return actions;
}
} // namespace desktop_input
