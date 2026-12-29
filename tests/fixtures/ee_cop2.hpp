#pragma once
#include "ps2/cop2.hpp"

// CPU-only probes use the native scene path without a VU1 worker.
namespace ps2 {
std::uint32_t cfc2(Cpu &c, std::uint32_t reg) { return cop2::read(c, reg); }
void ctc2(Cpu &c, std::uint32_t reg, std::uint32_t value) {
    cop2::write(c, reg, value, [](std::uint32_t) {});
}
} // namespace ps2
