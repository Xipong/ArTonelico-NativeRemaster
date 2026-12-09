#pragma once
#include "at1_source_witness.hpp"

#include "ps2/memory.hpp"
#include <stdexcept>

namespace ps2::frame_finish_source {
inline void authenticate() {
    static constexpr source_witness::Hash witnesses[]{
        {0x106778, 0x28, 0x300925b4},
        {0x10681c, 0x10, 0xc05ad107},
        {0x106a0c, 0x160, 0x31f6fa52},
        {0x106b6c, 0xfc, 0x84c662cf},
        {0x13a124, 0x54, 0x69613555},
        {0x14eea0, 0x1c, 0xccdd8b21},
        {0x183dc4, 0x10, 0xbbbd1f49},
        {0x33dc68, 0x98, 0xcb50aadd},
        {0x343450, 0x30, 0xeeb7cf81},
        {0x343570, 0x138, 0x69514afa},
    };
    if (!source_witness::matches<source_witness::Proof::frame_finish, witnesses>())
        throw std::runtime_error("Frame cadence source changed");
}
[[noreturn]] inline void retired() {
    throw std::runtime_error("Retired frame graphics continuation has no native owner");
}
}
