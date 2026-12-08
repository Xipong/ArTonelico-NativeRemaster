#pragma once
#include "at1_guest_source_ram.hpp"
#include "at1_pointer.hpp"
#include <mutex>

namespace desktop_input { class PointerBridge; }
namespace ps2 { struct Cpu; }
namespace ps2::at1_pointer {
// Exact EVD-choice coordinator. No game dispatch/SDL calls, pad writes, or other UI.
// All methods are EE-owned EXCEPT on_frame_presented (render/present owner).
class Runtime {
public:
    explicit Runtime(desktop_input::PointerBridge &transport);
    // Independently COMPUTED hash of the actually loaded ELF, not a literal ID.
    // Once per cold boot; cancel on ELF replacement or an unsupported session.
    // A cancelled session cannot be rebound. Start a fresh process instead.
    bool bind_cold_boot(std::string_view computed_boot_elf_sha256);
    void cancel();
    void reset_timeline(std::uint32_t timeline);
    // Parent's modal arbiter: release BEFORE another publisher acquires transport.
    // Acquisition requires a NEW draw; it never resurrects an older publication.
    void set_modal_owner(bool owns_choice);
    bool has_choice_draw() const noexcept { return collected_valid_; }
    Binding binding() const noexcept { return live_; }

    // Direct AOT PRE labels: 195d74(a1 descriptor reload), 18bdd0(a0 D/a1 group),
    // 18c0a8(s1 D after native result), 2bee10(s0 M/sp bbox before restores).
    void before_instruction(Cpu &, std::uint32_t pc, ::at1::source_ui::SourceRamView ram);
    // ONLY original 11e870 local load operand, immediately before AND 0x2000.
    // This expression consumes one queued activation; nothing persists to a later
    // selector, yield or frame. Execute the original AND/branches/result unchanged.
    std::uint32_t selector_pressed(Cpu &, ::at1::source_ui::WritableSourceRamView ram, std::uint32_t original);

    // EE: immediately BEFORE posting render queue::kPresent, using its exact arg0.
    // Actual runtime frame_count()==frames_run(); reject uint32 wrap/clock drift.
    void on_frame_submitted(std::uint64_t frame);
    // Render owner: AFTER actual surface present; false on acquire/skip/failure.
    // Never pass success just because on_present returned (GPU can skip acquire).
    // Only immutable submitted copies + thread-safe host transport are touched.
    bool on_frame_presented(std::uint64_t frame, bool success, std::uint32_t timeline=0);
private:
    struct Submitted { std::uint64_t frame{}; Snapshot snapshot{}; bool valid{}; };
    void invalidate_choice();
    void revoke_locked();
    bool rotate_locked();
    desktop_input::PointerBridge &transport_;
    Bridge bridge_{""}; // semantic object: EE thread ONLY
    Binding live_{};
    std::uint64_t generation_{}, consumed_generation_{};
    bool boot_attempted_{}, enabled_{};
    Snapshot collected_{};
    bool collected_valid_{};
    std::mutex mutex_;
    // post_present allows <=2 outstanding AFTER posting; pre-post can be third.
    std::array<Submitted, 3> submitted_{};
    Snapshot presented_{};
    bool presented_valid_{}, owns_{};
    std::uint64_t epoch_{}, last_submitted_{}, last_presented_{};
    std::uint32_t timeline_{};
};
Runtime &session();
} // namespace ps2::at1_pointer
