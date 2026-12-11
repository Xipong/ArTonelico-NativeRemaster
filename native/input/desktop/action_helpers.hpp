#pragma once
#include "at1_pointer.hpp"
#include "at1_source_ram_view.hpp"
#include "desktop_pointer.hpp"

namespace ps2::at1_desktop_pointer::detail {
inline bool native_pad_activity(::at1::source_ui::SourceRamView ram) {
    return at1_pointer::pad_activity(ram.u32(0xadea30),ram.u32(0xadea28));
}
using desktop_input::PointerAction;
inline bool selects_row(PointerAction action) {
    return action == PointerAction::hover || action == PointerAction::activate;
}

// A motion performs the selector's focus step only. A click independently
// resolves its own position and must pass the bridge's normal release check.
template<class Snapshot, class Resolve>
auto row_action(const desktop_input::PointerCommand &command, const Snapshot &image, Resolve resolve) {
    using Kind = at1_pointer::EventKind;
    using Action = decltype(resolve(at1_pointer::Event{}));
    if (!selects_row(command.action) || command.x < 0 || command.x >= 65536 ||
        command.y < 0 || command.y >= 65536) return Action{};
    const bool hovering = command.action == PointerAction::hover;
    at1_pointer::Event event{hovering ? Kind::move : Kind::primary_down,
        double(command.x), double(command.y), image.frame, image.viewport.revision};
    const auto focus = resolve(event);
    if (hovering || focus.kind != at1_pointer::ActionKind::focus) return focus;
    event.kind = Kind::primary_up;
    return resolve(event);
}
// The presented selection may lag behind the last motion. Skip the native
// setter only if this row is already focused in the live list widget.
template<class Action>
bool needs_list_focus(const desktop_input::PointerCommand &command, const Action &action,
                      ::at1::source_ui::SourceRamView ram) {
    return action.kind!=at1_pointer::ActionKind::none &&
        (command.action!=PointerAction::hover || ram.s16(action.widget+1088)!=action.ordinal);
}

// Resolve a burst against one immutable presented list before changing it.
// A click/cancel at the head is a barrier: it must never be replayed against
// rows shifted by the wheel. The checked setter commits only the final focus.
template<class Resolve>
auto list_scroll_batch(desktop_input::PointerBridge &transport,std::uint64_t frame,
                       std::uint64_t surface,const desktop_input::PointerCommand &first,Resolve resolve) {
    auto action=resolve(first,-1);
    if(action.kind!=at1_pointer::ActionKind::focus)return action;
    desktop_input::PointerCommand next{};
    for(unsigned n=1;n<16 && transport.take(frame,surface,next,true);++n) {
        auto step=resolve(next,action.ordinal);
        if(step.kind==at1_pointer::ActionKind::focus)action=step;
    }
    return action;
}
} // namespace ps2::at1_desktop_pointer::detail
