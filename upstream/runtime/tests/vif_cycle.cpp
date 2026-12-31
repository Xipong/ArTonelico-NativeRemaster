#include "graphics_sync.hpp"
#include "vif_cycle.hpp"
#include "ps2/generated.hpp"

#include <stdexcept>

int main() {
    using namespace ps2;
    using namespace ps2::test::vif_cycle;
    Port{0, g_vu0_mem, g_vu0_code, vu::code_changed}.run();
    vif::reset();
    launch_vu0();
    reenter_vu0();

    Cpu controls{};
    ctc2(controls, 31, 0xdead0000u | entry);
    check(cfc2(controls, 31) == entry, "CMSAR1 reads back the microinstruction address", 1);
    check(vu::regs().vi[1] == 0x43 && vu::regs().tpc == 8,
          "CMSAR1 leaves VU0 untouched without a VU1 worker", 0);

    graphics_sync::reset();
    control_ports([] { return graphics_sync::read(0x10003020u); });
    // This adapter owns geometry directly. Neither a raw DIRECT payload
    // nor VU1 microcode may enter its native scene path.
    for (const auto command : {0x50000000u, 0x50000001u, 0x5100ffffu, 0xd1000000u, 0x4a010000u,
                               0x6c010000u, 0x14000000u, 0x95000000u, 0x17000000u}) {
        bool rejected = false;
        try { vif::transfer_words(1, &command, 1); }
        catch (const std::runtime_error &) { rejected = true; }
        check(rejected, "raw graphics transport must reject before any payload arrives", 1);
    }
    feed(1, {0x13000000u, kMark | 0x4567u});
    check(vif::read(1, 0x30) == 0x4567u, "rejected headers leave no pending payload before FLUSHA and MARK", 1);
    return result();
}
