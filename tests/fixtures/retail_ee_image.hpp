#pragma once

#include "../../native/at1_retail_elf.hpp"
#include <fstream>
#include <stdexcept>

namespace ee_fixture {
// The AOT preparation authenticates the ELF. Copy its initialized segment
// directly into guest RAM before executing the fixture.
inline void load_retail_payload(const char *path, std::uint8_t *ram) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (input.tellg() != ps2::RetailElf::file_size)
        throw std::runtime_error("unexpected retail ELF size");
    input.seekg(ps2::RetailElf::file_offset);
    if (!input.read(reinterpret_cast<char *>(ram + ps2::RetailElf::guest_base),
                    ps2::RetailElf::initialized_size)) {
        throw std::runtime_error("cannot load retail ELF payload");
    }
}
}
