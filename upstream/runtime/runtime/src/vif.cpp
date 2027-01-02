#include "graphics_sync.hpp"
#include "ps2/vif_transfer.hpp"

#include <cstdio>
#include <stdexcept>

namespace ps2::vif {

// This source supplies native geometry directly. Keep VIF1's register
// and interrupt behavior, but reject raw geometry before buffering data.
struct Output {
    static void mask_path3(bool masked) { graphics_sync::set_path3_masked(masked); }

    static void inspect(int unit, Command command) {
        if (const auto count = command.direct_qwc())
            graphics_sync::retired_transfer(graphics_sync::Port::vif_direct, count);
        if (unit == 1 && command.uses_vu()) {
            char message[128];
            std::snprintf(message, sizeof message, "Native scene received retired VU1 command 0x%08X", command.word);
            throw std::runtime_error(message);
        }
    }
};

} // namespace ps2::vif

#include "ee/vif_port.inl"
