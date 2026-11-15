#pragma once
#include "at1_pointer.hpp"

namespace desktop_input { class PointerBridge; }
namespace ps2::at1_pointer {
// Uses the EXISTING host/desktop_pointer.hpp API; parent owns modal arbitration.
// Construct once per cold boot. All methods except host transport itself: EE only.
class DesktopAdapter {
public:
    DesktopAdapter(std::string_view boot_elf_sha256, desktop_input::PointerBridge &transport);
    void begin_frame(); // before collecting this frame's native draw observations
    bool observe_choice_draw(std::span<const std::uint8_t> ram, Binding binding, DrawCapture draw);
    // Call after the matching frame was presented, ONLY while this adapter owns
    // the modal menu surface. false invalidates its publication; dialogue owner
    // may then publish its own independently verified Surface.
    bool publish_presented(std::uint64_t frame);
    // Before original L_0011E830, a0=selector. At most one confirm intent per call.
    Action drain_selector(std::uint64_t host_frame, Binding live,
                          std::span<std::uint8_t> ram, std::uint32_t selector);
    void deactivate(); // parent calls BEFORE handing surface ownership elsewhere
private:
    Bridge bridge_;
    desktop_input::PointerBridge &transport_;
    Snapshot pending_{}, presented_{};
    bool pending_valid_{}, presented_valid_{};
    std::uint64_t surface_generation_{};
};
} // namespace ps2::at1_pointer
