#pragma once
#include "at1_source_witness.hpp"

#include "at1_graphics_boot_source.hpp"
#include "ps2/memory.hpp"
#include <stdexcept>

namespace ps2::graphics_sdk_source {
inline void retain_plugin(Cpu &c) { c.r[16].d[0]=c.r[4].d[0]; }
inline void require_source() {
    if (!source_witness::matches<source_witness::Proof::graphics_sdk>())
        throw std::runtime_error("Native graphics source lifecycle changed");
}
} // namespace ps2::graphics_sdk_source
