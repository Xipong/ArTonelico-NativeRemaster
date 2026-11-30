#pragma once

#include "ps2/cpu.hpp"

#include <cstdint>

namespace ps2::state {
class Stream;
}

namespace ps2::vu {

void state(ps2::state::Stream &s);

void run(std::uint32_t address);
std::uint32_t tpc();
// MPG can specify exactly which 512-byte microcode pages it replaced.
// Other writers (including savestate restore) invalidate the whole unit.
constexpr std::uint32_t code_page_mask(std::uint32_t offset, std::uint32_t size) {
    if (!size) return 0;
    const auto first = offset / 512u, last = (offset + size - 1) / 512u;
    return (UINT32_MAX >> (31u - last)) & (UINT32_MAX << first);
}
void code_changed();
void code_changed(std::uint32_t pages);
Vu0Regs &regs();

}
