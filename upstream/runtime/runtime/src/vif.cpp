#include "graphics_sync.hpp"

#include <cstdio>
#include <stdexcept>

namespace ps2::vif {

// This source supplies native geometry directly. Keep VIF1's register
// and interrupt behavior, but reject raw geometry before buffering data.
struct Output {
    static void mask_path3(bool masked) { graphics_sync::set_path3_masked(masked); }

    static void inspect(int unit, std::uint32_t command) {
        const auto op = (command >> 24) & 0x7Fu;
        if (op == 0x50 || op == 0x51) {
            const auto count = command & 0xFFFFu;
            graphics_sync::retired_transfer(graphics_sync::Port::vif_direct, count ? count : 65536u);
        }
        if (unit == 1 && (op == 0x14 || op == 0x15 || op == 0x17 || op == 0x4A || (op & 0x60u) == 0x60u)) {
            char message[128];
            std::snprintf(message, sizeof message, "Native scene received retired VU1 command 0x%08X", command);
            throw std::runtime_error(message);
        }
    }
};

} // namespace ps2::vif

#include "ee/vif_port.inl"
