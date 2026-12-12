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

template<class Snapshot, class Resolve>
auto row_action(const desktop_input::PointerCommand &command, const Snapshot &image, Resolve resolve) {
    using Kind = at1_pointer::EventKind;
    using Action = decltype(resolve(at1_pointer::Event{}));
    if (!selects_row(command.action) || command.x < 0 || command.x >= 65536 ||
        command.y < 0 || command.y >= 65536) return Action{};
    const bool hovering = command.action == PointerAction::hover;
    return resolve(at1_pointer::Event{hovering ? Kind::move : Kind::primary_down,
        double(command.x), double(command.y), image.frame, image.viewport.revision});
}
// The presented selection may lag behind the last motion. Skip the native
// setter only if this row is already focused in the live list widget.
template<class Action>
bool needs_list_focus(const desktop_input::PointerCommand &command, const Action &action,
                      ::at1::source_ui::SourceRamView ram) {
    return action.kind!=at1_pointer::ActionKind::none &&
        (command.action!=PointerAction::hover || ram.s16(action.widget+1088)!=action.ordinal);
}

inline bool scrolls_list(PointerAction action) {
    return action==PointerAction::increment || action==PointerAction::decrement;
}

template<class Bridge,class Snapshot,class Binding,class Update>
auto list_action(desktop_input::PointerBridge &transport,std::uint64_t frame,std::uint64_t surface,
                 std::uint64_t revision,const desktop_input::PointerCommand &first,Bridge &bridge,
                 const Snapshot &image,Binding binding,::at1::source_ui::SourceRamView ram,Update call) {
    if (!scrolls_list(first.action)) {
        return row_action(first,image,[&](auto event) {
            return bridge.handle(event,image,binding,ram,call);
        });
    }
    const auto direction=[](PointerAction a){ return a==PointerAction::increment ? -1 : 1; };
    at1_pointer::Event event{at1_pointer::EventKind::move,double(first.x),double(first.y),image.frame,revision};
    unsigned count=1;
    // A queued click or cancel is a barrier. Never apply it to shifted rows.
    return bridge.scroll(event,direction(first.action),image,binding,ram,call,[&](auto &e,int &step) {
        desktop_input::PointerCommand next{};
        if (count>=16 || !transport.take(frame,surface,next,true)) return false;
        ++count;
        e.x=next.x;
        e.y=next.y;
        step=direction(next.action);
        return true;
    });
}
} // namespace ps2::at1_desktop_pointer::detail
