#pragma once
#include "at1_source_ram_view.hpp"
#include "ps2/memory.hpp"

namespace ps2 {
// Passing the view does not borrow the RAM backing. Each bounded read
// materializes only its matching device writes; legacy span users fence all.
inline ::at1::source_ui::SourceRamView guest_source_ram() noexcept {
    return {static_cast<const std::uint8_t *>(ram_identity()),kRamSize,ram_observe};
}
}
