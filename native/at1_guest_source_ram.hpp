#pragma once
#include "at1_source_ram_view.hpp"
#include "ps2/memory.hpp"

namespace ps2 {
// Passing the view does not borrow the RAM backing. Each bounded read
// materializes the ordered prefix ending at its last overlapping device write.
inline ::at1::source_ui::SourceRamView guest_source_ram() noexcept {
    return {static_cast<const std::uint8_t *>(ram_identity()),kRamSize,ram_observe};
}
inline ::at1::source_ui::WritableSourceRamView writable_guest_source_ram() noexcept {
    return {guest_source_ram(), store_ram<std::uint16_t>};
}
}
