#pragma once

#include "at1_native_music.hpp"
#include "at1_retail_elf.hpp"
#include "ps2/memory.hpp"
#include "ps2/mmi.hpp"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <random>
#include <stdexcept>
#include <vector>

// Each standalone probe owns one guest. Unexpected device access fails the probe.
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
std::uint8_t slow_ld8(unsigned) { throw std::runtime_error("unexpected device byte"); }
std::uint16_t slow_ld16(unsigned) { throw std::runtime_error("unexpected device halfword"); }
std::uint32_t slow_ld32(unsigned) { throw std::runtime_error("unexpected device word"); }
void slow_st16(unsigned, std::uint16_t) { throw std::runtime_error("unexpected device store"); }
void set32(Reg128 &reg, std::uint32_t value) { reg.sd[0] = static_cast<std::int32_t>(value); }

void load_adx_guest(const char *path) {
    std::ifstream file(path, std::ios::binary);
    const std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(file), {}};
    const auto elf = RetailElf(bytes).bytes();
    if (elf.empty()) throw std::runtime_error("expected the Japanese retail ELF");
    // Its sole PT_LOAD maps the file at 0x1000 to EE RAM at 0x100000.
    const auto segment = elf.subspan(0x1000, 0x97a6b8);
    std::copy(segment.begin(), segment.end(), g_ram + 0x100000);
}
}
