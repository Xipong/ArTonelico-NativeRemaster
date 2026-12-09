#pragma once
#include "at1_source_witness.hpp"

#include "at1_graphics_boot_source.hpp"
#include "ps2/memory.hpp"
#include <stdexcept>

namespace ps2::graphics_sdk_source {
inline void require_source() {
    static constexpr source_witness::Hash witnesses[]{
        {0x14ce04, 0x12c, 0xb12d398c},
        {0x30c098, 0x2e0, 0xf3820e16},
        {0x14ef5c, 0x88, 0xc902e06f},
        {0x335fb8, 0x118, 0x63a40e88},
    };
    if (!source_witness::matches<source_witness::Proof::graphics_sdk, witnesses>())
        throw std::runtime_error("Native graphics source lifecycle changed");
}
} // namespace ps2::graphics_sdk_source
