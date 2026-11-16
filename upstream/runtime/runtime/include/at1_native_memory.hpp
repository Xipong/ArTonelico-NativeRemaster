#pragma once
#include "ps2/cpu.hpp"
namespace ps2::at1_native_memory {
// Retail memset nonterminal 32-byte iterations. Zero means unchanged fallback.
unsigned fill_blocks(Cpu &c);
}
