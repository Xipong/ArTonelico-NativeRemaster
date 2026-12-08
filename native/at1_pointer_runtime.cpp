#include "at1_pointer_runtime.hpp"
#include "desktop_pointer.hpp"
#include "ps2/cpu.hpp"
#include "ps2/system.hpp"
#include <limits>

namespace ps2::at1_pointer {
namespace {
bool descriptor_ok(::at1::source_ui::SourceRamView ram, std::uint32_t d) {
    return d && std::uint64_t(d) + 0x5abc <= ram.size() &&
        std::uint64_t(d) + 0x5abc <= 32u * 1024u * 1024u;
}
bool same_layout(const Snapshot &a, const Snapshot &b) {
    if (!(a.binding == b.binding) || a.menu != b.menu || a.count != b.count) return false;
    for (int i = 0; i < a.count; ++i) {
        const auto &x = a.items[i], &y = b.items[i];
        if (x.source != y.source || x.selectable != y.selectable || x.confirmable != y.confirmable ||
            x.rect.left != y.rect.left || x.rect.top != y.rect.top ||
            x.rect.right != y.rect.right || x.rect.bottom != y.rect.bottom) return false;
    }
    return true;
}
}
Runtime::Runtime(desktop_input::PointerBridge &transport) : transport_(transport) {}
bool Runtime::bind_cold_boot(std::string_view hash) {
    if (boot_attempted_) { cancel(); return false; }
    boot_attempted_ = true;
    enabled_ = hash == retail_sha256;
    bridge_ = Bridge(hash);
    invalidate_choice();
    return enabled_;
}
void Runtime::revoke_locked() {
    submitted_ = {}; presented_ = {}; presented_valid_ = false;
    // A retired choice owner must not clear a dialogue/crafting publication.
    if (owns_) transport_.clear();
}
bool Runtime::rotate_locked() {
    if (epoch_ == std::numeric_limits<std::uint64_t>::max()) {
        revoke_locked(); owns_ = false; return false;
    }
    ++epoch_; return true;
}
void Runtime::invalidate_choice() {
    live_ = {}; collected_ = {}; collected_valid_ = false; bridge_.cancel();
    std::lock_guard lock(mutex_);
    revoke_locked();
}
void Runtime::cancel() {
    enabled_ = false; invalidate_choice();
    std::lock_guard lock(mutex_);
    owns_ = false; // delayed present callbacks can no longer clear another owner
}
void Runtime::reset_timeline(std::uint32_t timeline) {
    live_={}; collected_={}; collected_valid_=false; bridge_.cancel();
    std::lock_guard lock(mutex_);
    revoke_locked();
    owns_=false;
    last_submitted_=last_presented_=0;
    timeline_=timeline;
    // Keep the verified ELF and lifetime serial; an old command cannot
    // become valid merely because its guest address and frame are reused.
    if (!rotate_locked()) enabled_=false;
}
void Runtime::set_modal_owner(bool own) {
    own = own && enabled_;
    std::lock_guard lock(mutex_);
    if (owns_ == own) return;
    revoke_locked();
    owns_ = own;
    // Release discards collection; acquisition may use the fresh draw already
    // captured THIS EE frame so the parent can arbitrate immediately pre-submit.
    if (!owns_ || collected_.frame != ps2::frame_count()) {
        collected_ = {}; collected_valid_ = false;
    }
    bridge_.cancel();
    if (owns_) { transport_.clear(); rotate_locked(); }
}
void Runtime::before_instruction(Cpu &c, std::uint32_t pc, ::at1::source_ui::SourceRamView ram) {
    if (!enabled_) return;
    if (pc == 0x195d74) { // parser a1 = destination D, before any descriptor rewrite
        if (live_.descriptor == c.r[5].w[0]) invalidate_choice();
        return;
    }
    if (pc == 0x18bdd0) {
        const auto d = c.r[4].w[0];
        const int group = static_cast<std::int32_t>(c.r[5].w[0]);
        if (!descriptor_ok(ram, d)) { invalidate_choice(); return; }
        if (ram[d + 1110] == 0) {
            // Repeated ACTIVE entry must never manufacture a new generation.
            invalidate_choice();
            if (group < 0 || group >= 20 || generation_ == std::numeric_limits<std::uint64_t>::max()) return;
            live_ = {d, ++generation_, group};
        } else if (ram[d + 1110] != 1 || live_.descriptor != d || live_.group != group) {
            invalidate_choice(); // never adopt an already-active unknown lifetime
        }
        return;
    }
    if (pc == 0x18c0a8) {
        // r17 still D. Native confirm/cancel and its original mapping ran FIRST.
        const auto d = c.r[17].w[0];
        if (d == live_.descriptor && (!descriptor_ok(ram, d) || ram[d + 1110] != 1)) invalidate_choice();
        return;
    }
    if (pc == 0x2bee10) {
        const auto frame = ps2::frame_count();
        collected_valid_ = bridge_.capture(ram, live_, {pc, c.r[16].w[0], c.r[29].w[0], frame},
                                           {0, 0, 65536, 65536, 1}, collected_);
        // Never hold the guest SP or defer a RAM read to the render thread.
    }
}
void Runtime::on_frame_submitted(std::uint64_t frame) {
    std::lock_guard lock(mutex_);
    const bool clock_ok = frame && frame <= std::numeric_limits<std::uint32_t>::max() &&
        frame == ps2::frame_count() && frame > last_submitted_;
    if (!clock_ok) { revoke_locked(); collected_valid_ = false; return; }
    last_submitted_ = frame;
    auto *slot = &submitted_[0];
    for (auto &candidate : submitted_) if (!candidate.frame) { slot = &candidate; break; }
    if (slot->frame) revoke_locked(); // bounded overrun: refusal, never latest-draw fallback
    *slot = {frame, collected_, owns_ && enabled_ && collected_valid_ && collected_.frame == frame &&
                                collected_.binding.generation != consumed_generation_};
    collected_ = {}; collected_valid_ = false;
}
bool Runtime::on_frame_presented(std::uint64_t frame, bool success, std::uint32_t timeline) {
    std::lock_guard lock(mutex_);
    // FIFO native queue supplies monotonic IDs. A duplicate/out-of-order completion
    // cannot resurrect or revoke a newer successful surface.
    if (timeline != timeline_ || frame <= last_presented_) return false;
    last_presented_ = frame;
    Submitted *slot = nullptr;
    for (auto &candidate : submitted_) if (candidate.frame == frame) { slot = &candidate; break; }
    if (!owns_) return false;
    if (!success || !slot || !slot->valid) { revoke_locked(); return false; }
    const auto next = slot->snapshot;
    *slot = {};
    if (!presented_valid_ || !same_layout(next, presented_)) {
        if (!rotate_locked()) return false;
    }
    presented_ = next; presented_valid_ = true;
    transport_.publish({desktop_input::SurfaceKind::menu, epoch_, frame, false, false});
    return true;
}
std::uint32_t Runtime::selector_pressed(Cpu &c, ::at1::source_ui::WritableSourceRamView ram, std::uint32_t original) {
    if (!enabled_ || !live_.generation || consumed_generation_ == live_.generation) return original;
    std::lock_guard lock(mutex_);
    const auto selector = c.r[4].w[0]; // exact native Q, before any navigation changes a0
    const auto frame = ps2::frame_count();
    if (!owns_ || !presented_valid_ || selector != presented_.menu + 28) return original;
    if (!(live_ == presented_.binding) || frame < presented_.frame || frame - presented_.frame > 2) {
        bridge_.cancel(); revoke_locked(); return original;
    }
    desktop_input::PointerCommand command;
    for (unsigned n = 0; n < 16 && transport_.take(frame, epoch_, command); ++n) {
        bridge_.cancel();
        if (command.action != desktop_input::PointerAction::activate ||
            command.x < 0 || command.x >= 65536 || command.y < 0 || command.y >= 65536) continue;
        Event event{EventKind::primary_down, double(command.x), double(command.y), presented_.frame, 1};
        if (bridge_.handle(event, presented_, live_, ram, selector).kind != ActionKind::focus) continue;
        event.kind = EventKind::primary_up;
        const auto action = bridge_.handle(event, presented_, live_, ram, selector);
        if (action.kind == ActionKind::confirm) {
            // Discard the remainder after ONE activation. No retained pulse,
            // global input mutation, fabricated return, or navigation override.
            // 0x2000 makes the original confirm path win THIS evaluation even
            // when controller cancel/navigation was pressed simultaneously.
            consumed_generation_ = live_.generation;
            collected_ = {}; collected_valid_ = false;
            revoke_locked();
            return action.pressed_mask;
        }
    }
    return original;
}
Runtime &session() { static Runtime instance(desktop_input::pointer_bridge()); return instance; }
} // namespace ps2::at1_pointer
