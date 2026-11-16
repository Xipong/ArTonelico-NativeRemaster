#pragma once

#include "ps2/cpu.hpp"

namespace ps2::at1_native_lzr {

// Called only at the source-bound 0x1037F0 token boundary. Advances complete,
// prevalidated tokens which fit the original EE budget. False leaves execution
// at that same boundary (possibly after a batch); true selects the original
// 0x1039AC completion. Allocation, stack, preemption and return remain AOT-owned.
bool decode_tokens(Cpu &c) noexcept;

}
