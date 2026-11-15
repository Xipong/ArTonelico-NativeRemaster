#include "at1_pointer_desktop.hpp"
#include "desktop_pointer.hpp" // parent include dir: runtime-desktop-v2/host
#include <limits>

namespace ps2::at1_pointer {
namespace {
bool same_layout(const Snapshot &a, const Snapshot &b) {
    if (!(a.binding == b.binding) || a.menu != b.menu || a.count != b.count) return false;
    for (int i = 0; i != a.count; ++i) {
        const auto &x = a.items[i], &y = b.items[i];
        if (x.source != y.source || x.selectable != y.selectable || x.confirmable != y.confirmable ||
            x.rect.left != y.rect.left || x.rect.top != y.rect.top ||
            x.rect.right != y.rect.right || x.rect.bottom != y.rect.bottom) return false;
    }
    return true;
}
}
DesktopAdapter::DesktopAdapter(std::string_view hash, desktop_input::PointerBridge &transport)
    : bridge_(hash), transport_(transport) {}
void DesktopAdapter::begin_frame() { pending_valid_ = false; }
bool DesktopAdapter::observe_choice_draw(std::span<const std::uint8_t> ram,
                                         Binding binding, DrawCapture draw) {
    // Host already excluded black bars and normalized its fitted viewport.
    // 65535 remains inside the last pixel; 65536 is outside, NOT the divisor 65535.
    pending_valid_ = bridge_.capture(ram, binding, draw, {0, 0, 65536, 65536, 1}, pending_);
    return pending_valid_;
}
bool DesktopAdapter::publish_presented(std::uint64_t frame) {
    if (!pending_valid_ || pending_.frame != frame) { deactivate(); return false; }
    if (!presented_valid_ || !same_layout(pending_, presented_)) {
        if (surface_generation_ == std::numeric_limits<std::uint64_t>::max()) {
            deactivate(); return false;
        }
        ++surface_generation_; // transport epoch, deliberately NOT native lifetime
        bridge_.cancel();
    }
    presented_ = pending_; presented_valid_ = true; pending_valid_ = false;
    // Exact current API queues menu activate regardless of can_advance.
    // Native menu RMB/cancel has not been integrated; explicitly disabled here.
    transport_.publish({desktop_input::SurfaceKind::menu, surface_generation_, frame, false, false});
    return true;
}
Action DesktopAdapter::drain_selector(std::uint64_t frame, Binding live,
                                      std::span<std::uint8_t> ram, std::uint32_t selector) {
    if (!presented_valid_ || selector != presented_.menu + 28) return {};
    if (!(live == presented_.binding) || frame < presented_.frame || frame - presented_.frame > 2) {
        deactivate(); return {};
    }
    desktop_input::PointerCommand command;
    for (unsigned n = 0; n != 16 && transport_.take(frame, surface_generation_, command); ++n) {
        // take() owns host frame/generation freshness; live native state is checked below.
        if (command.action == desktop_input::PointerAction::cancel) { bridge_.cancel(); continue; }
        if (command.x < 0 || command.x > 65535 || command.y < 0 || command.y > 65535) continue;
        // The existing host API emits one logical activate, not motion/down/up.
        // A queued command is applied only to the unchanged presented layout;
        // publish_presented changes the transport epoch whenever that layout changes.
        bridge_.cancel();
        Event event{EventKind::primary_down, double(command.x), double(command.y), presented_.frame, 1};
        const auto focus = bridge_.handle(event, presented_, live, ram, selector);
        if (focus.kind != ActionKind::focus) continue;
        event.kind = EventKind::primary_up;
        const auto action = bridge_.handle(event, presented_, live, ram, selector);
        if (action.kind == ActionKind::confirm) return action;
    }
    return {};
}
void DesktopAdapter::deactivate() {
    bridge_.cancel(); pending_valid_ = presented_valid_ = false;
    pending_ = {}; presented_ = {}; transport_.clear();
}
} // namespace ps2::at1_pointer
