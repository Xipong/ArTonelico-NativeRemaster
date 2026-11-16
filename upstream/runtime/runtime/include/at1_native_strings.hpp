#pragma once
#include "ps2/cpu.hpp"
namespace ps2::at1_native_strings {
// Exact retail strlen nonzero-loop batches. Terminal chunks and all refused
// states retain original AOT. No memory writes, allocation or retained state.
unsigned skip_nonzero(Cpu &, unsigned stride);
}
