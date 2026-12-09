#pragma once
#include "at1_source_witness.hpp"

#include "ps2/memory.hpp"
#include <stdexcept>

namespace ps2::frame_finish_source {
inline void authenticate() {
    if (!source_witness::matches<source_witness::Proof::frame_finish>())
        throw std::runtime_error("Frame cadence source changed");
}
[[noreturn]] inline void retired() {
    throw std::runtime_error("Retired frame graphics continuation has no native owner");
}
}
