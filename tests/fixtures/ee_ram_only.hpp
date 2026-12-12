#pragma once

#include "ps2/memory.hpp"
#include <cstdlib>
#include <stdexcept>

// Include in the backing translation unit of CPU fixtures that only admit
// RAM and scratchpad accesses. Production EE load/store helpers still run.
namespace ee_fixture {
inline void check(bool valid, const char *why) {
    if (!valid) throw std::runtime_error(why);
}

[[noreturn]] inline void reject_mmio(const char *message) {
#ifdef AT1_FIXTURE_ABORT_MMIO
    (void)message;
    std::abort();
#else
    throw std::runtime_error(message);
#endif
}
}
#undef AT1_FIXTURE_ABORT_MMIO

namespace ps2 {
alignas(64) std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};

std::uint8_t slow_ld8(std::uint32_t) { ee_fixture::reject_mmio("unexpected 8-bit MMIO read"); }
std::uint16_t slow_ld16(std::uint32_t) { ee_fixture::reject_mmio("unexpected 16-bit MMIO read"); }
std::uint32_t slow_ld32(std::uint32_t) { ee_fixture::reject_mmio("unexpected 32-bit MMIO read"); }
std::uint64_t slow_ld64(std::uint32_t) { ee_fixture::reject_mmio("unexpected 64-bit MMIO read"); }
void slow_ld128(std::uint32_t, Reg128&) { ee_fixture::reject_mmio("unexpected FIFO read"); }
void slow_st8(std::uint32_t, std::uint8_t) { ee_fixture::reject_mmio("unexpected 8-bit MMIO write"); }
void slow_st16(std::uint32_t, std::uint16_t) { ee_fixture::reject_mmio("unexpected 16-bit MMIO write"); }
void slow_st32(std::uint32_t, std::uint32_t) { ee_fixture::reject_mmio("unexpected 32-bit MMIO write"); }
void slow_st64(std::uint32_t, std::uint64_t) { ee_fixture::reject_mmio("unexpected 64-bit MMIO write"); }
void slow_st128(std::uint32_t, const Reg128&) { ee_fixture::reject_mmio("unexpected FIFO write"); }
}
