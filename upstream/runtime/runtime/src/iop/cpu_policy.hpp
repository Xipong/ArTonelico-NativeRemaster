#pragma once

#include "iop/cpu_memory.hpp"

namespace ps2::iop {

// No debugger on the player path. Both decisions fold away in the interpreter.
struct CpuPolicy {
    static constexpr bool blocks = true;
    static constexpr void step(const Cpu &, std::uint32_t) {}
};

}
