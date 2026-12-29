#include "graphics_sync.hpp"
#include "vif_cycle.hpp"

#include <stdexcept>

int main() {
    using namespace ps2;
    using namespace ps2::test::vif_cycle;
    Port{0, g_vu0_mem, g_vu0_code, 2, vu::code_changed}.run();
    vif::reset();
    launch_vu0();
    reenter_vu0();

    graphics_sync::reset();
    control_ports([] { return graphics_sync::read(0x10003020u); }, 2);
    // This adapter owns geometry directly. Neither a raw DIRECT payload
    // nor VU1 microcode may enter its native scene path.
    for (const auto command : {0x50000000u, 0x50000001u, 0x5100ffffu, 0x4a010000u, 0x6c010000u, 0x14000000u}) {
        bool rejected = false;
        try { vif::transfer_words(1, &command, 1); }
        catch (const std::runtime_error &) { rejected = true; }
        check(rejected, "raw graphics transport must reject before any payload arrives", 1);
    }
    return result();
}
