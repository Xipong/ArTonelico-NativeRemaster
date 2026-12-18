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

    // Both the ordered event stream and the polled pad use the same menu
    // directions. Opposite D-pad and left-stick bindings cancel each other.
    static constexpr unsigned dpad=(1u<<keymap::DpadUp)|(1u<<keymap::DpadDown)|
        (1u<<keymap::DpadLeft)|(1u<<keymap::DpadRight);
    unsigned menu_directions() const {
        const auto axis=[&](int a,int b,int stick_a,int stick_b) {
            const bool negative=down.test(a)||down.test(stick_a);
            const bool positive=down.test(b)||down.test(stick_b);
            return negative==positive ? 0u : 1u<<(negative?a:b);
        };
        return axis(keymap::DpadLeft,keymap::DpadRight,keymap::LeftLeft,keymap::LeftRight)|
               axis(keymap::DpadUp,keymap::DpadDown,keymap::LeftUp,keymap::LeftDown);
    }
};
inline ActionSnapshot resolve_actions(const keymap::Config &config, const Snapshot &state) {
    if(state.none())return {};
    ActionSnapshot actions;
    for (int action=0;action<keymap::ActionCount;++action)
        actions.down.set(action,action_down(config,state,action));
    actions.pointer_confirm=state.test(kPointerConfirm);
    actions.pointer_cancel=state.test(kPointerCancel);
    return actions;
}
} // namespace desktop_input
