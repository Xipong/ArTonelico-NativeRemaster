#pragma once
#include "at1_source_witness.hpp"

#include "ps2/memory.hpp"
#include <stdexcept>

namespace ps2::resource_lifecycle_source {
// These callers retain their game/resource work after the native image and
// surface cutover. Their removed pool allocation, release and diagnostic calls
// exclusively owned physical VRAM addresses and are not resource lifetimes.
inline void authenticate() {
    static constexpr source_witness::Hash witnesses[]{
        {0x107b5c, 0x8, 0xcfed3a3e},
        {0x1527d0, 0x8, 0x55c05b34},
        {0x152b7c, 0x8, 0x41cbccaa},
        {0x1537e4, 0x28, 0xd2aa9193},
        {0x154138, 0x8, 0x41cbccaa},
        {0x183d30, 0x8, 0x01af53ae},
        {0x2ce754, 0x38, 0xca1477a2},
        {0x2cecc8, 0x8, 0x41cbccaa},
    };
    if (!source_witness::matches<source_witness::Proof::resource_lifecycle, witnesses>())
        throw std::runtime_error("Native resource lifecycle source changed");
}
}
