#include "ee/hw.hpp"
#include "ipu/ipu.hpp"
#include "vu_micro.hpp"
#include "ps2/memory.hpp"
#include "ps2/ram_publication.inl"
#include "ps2/system.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>

namespace ps2 {

alignas(64) std::uint8_t g_ram[kRamSize + 64];
alignas(64) std::uint8_t g_spr[kScratchpadSize];
alignas(64) std::uint8_t g_vu0_code[4096];
alignas(64) std::uint8_t g_vu0_mem[4096];

namespace {
std::uint8_t *vu1_memory(std::uint32_t) {
    throw std::runtime_error("Native scene received a retired VU1 memory access");
}
void invalidate_vu_code(unsigned) { vu::code_changed(); }

template <class T>
void mirror_store(std::uint32_t at, const T &value) {
    note_ram_write(at, sizeof value);
    std::memcpy(g_ram + at, &value, sizeof value);
}
} // namespace
} // namespace ps2

#include "ee/memory_bus.inl"
