#pragma once

#include "ps2/memory.hpp"
#include <stdexcept>

// Include in the backing translation unit of CPU fixtures that only admit
// RAM and scratchpad accesses. Production EE load/store helpers still run.
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};

std::uint8_t slow_ld8(std::uint32_t) { throw std::runtime_error("unexpected 8-bit MMIO read"); }
std::uint16_t slow_ld16(std::uint32_t) { throw std::runtime_error("unexpected 16-bit MMIO read"); }
std::uint32_t slow_ld32(std::uint32_t) { throw std::runtime_error("unexpected 32-bit MMIO read"); }
std::uint64_t slow_ld64(std::uint32_t) { throw std::runtime_error("unexpected 64-bit MMIO read"); }
void slow_ld128(std::uint32_t, Reg128&) { throw std::runtime_error("unexpected FIFO read"); }
void slow_st8(std::uint32_t, std::uint8_t) { throw std::runtime_error("unexpected 8-bit MMIO write"); }
void slow_st16(std::uint32_t, std::uint16_t) { throw std::runtime_error("unexpected 16-bit MMIO write"); }
void slow_st32(std::uint32_t, std::uint32_t) { throw std::runtime_error("unexpected 32-bit MMIO write"); }
void slow_st64(std::uint32_t, std::uint64_t) { throw std::runtime_error("unexpected 64-bit MMIO write"); }
void slow_st128(std::uint32_t, const Reg128&) { throw std::runtime_error("unexpected FIFO write"); }
}
