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
} // namespace ps2::at1_desktop_pointer::detail
