#pragma once

#include "at1_retail_elf.hpp"
#include "ps2/memory.hpp"
#include <algorithm>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <vector>

namespace fixture {
inline std::vector<std::uint8_t> load_retail_ram(const char *path) {
    std::ifstream file(path, std::ios::binary);
    std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(file), {}};
    const auto elf = ps2::RetailElf(bytes).bytes();
    if (elf.empty()) throw std::runtime_error("expected the Japanese retail ELF");
    const auto segment = elf.subspan(ps2::RetailElf::file_offset, ps2::RetailElf::initialized_size);
    auto *base = ps2::g_ram + ps2::RetailElf::guest_base;
    std::copy(segment.begin(), segment.end(), base);
    std::fill(base + segment.size(), base + ps2::RetailElf::memory_size, 0);
    return bytes;
}
}
