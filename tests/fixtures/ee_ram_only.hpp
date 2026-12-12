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

// Slow accesses can name the very same RAM through an EE alias. Return to
// the production accessor after translation, keeping actual MMIO forbidden.
static std::uint32_t fixture_ram(std::uint32_t address, unsigned bytes) {
    auto offset = ram_address::offset(address);
    if (offset > kRamSize - bytes) ee_fixture::reject_mmio("unexpected non-RAM access");
    return offset;
}

std::uint8_t slow_ld8(std::uint32_t a) { return ld8(fixture_ram(a, 1)); }
std::uint16_t slow_ld16(std::uint32_t a) { return ld16(fixture_ram(a, 2)); }
std::uint32_t slow_ld32(std::uint32_t a) { return ld32(fixture_ram(a, 4)); }
std::uint64_t slow_ld64(std::uint32_t a) { return ld64(fixture_ram(a, 8)); }
void slow_ld128(std::uint32_t a, Reg128 &v) { ld128(fixture_ram(a, 16), v); }
void slow_st8(std::uint32_t a, std::uint8_t v) { st8(fixture_ram(a, 1), v); }
void slow_st16(std::uint32_t a, std::uint16_t v) { st16(fixture_ram(a, 2), v); }
void slow_st32(std::uint32_t a, std::uint32_t v) { st32(fixture_ram(a, 4), v); }
void slow_st64(std::uint32_t a, std::uint64_t v) { st64(fixture_ram(a, 8), v); }
void slow_st128(std::uint32_t a, const Reg128 &v) { st128(fixture_ram(a, 16), v); }
}
