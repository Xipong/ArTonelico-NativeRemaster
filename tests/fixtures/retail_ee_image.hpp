#pragma once

#include "../../native/at1_retail_elf.hpp"
#include <fstream>
#include <stdexcept>

namespace ee_fixture {
// The AOT preparation authenticates the ELF. Copy its initialized segment
// directly into guest RAM before executing the fixture.
inline void load_retail_payload(const char *path, std::uint8_t *ram, std::streamoff expected_size = 0) {
    std::ifstream input(path, std::ios::binary);
    if (expected_size) {
        input.seekg(0, std::ios::end);
        if (input.tellg() != expected_size) throw std::runtime_error("unexpected retail ELF size");
    }
    input.seekg(ps2::RetailElf::file_offset);
    if (!input.read(reinterpret_cast<char *>(ram + ps2::RetailElf::guest_base),
                    ps2::RetailElf::initialized_size)) {
        throw std::runtime_error("cannot load retail ELF payload");
    }
}
}
