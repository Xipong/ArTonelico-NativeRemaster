#pragma once
#include "at1_source_witness.hpp"

#include "ps2/memory.hpp"
#include <stdexcept>

namespace ps2::resource_lifecycle_source {
// These callers retain their game/resource work after the native image and
// surface cutover. Their removed pool allocation, release and diagnostic calls
// exclusively owned physical VRAM addresses and are not resource lifetimes.
inline void authenticate() {
    if (!source_witness::matches<source_witness::Proof::resource_lifecycle>())
        throw std::runtime_error("Native resource lifecycle source changed");
}
}
