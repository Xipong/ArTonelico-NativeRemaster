#pragma once
#include "ps2/disc.hpp"

namespace ps2::iop::io {
namespace {

constexpr char rom_region() { return 'J'; }

struct DiscFile {
    disc::NativeFile file;

    bool bind(const std::string &path, std::uint32_t &size) {
        file = disc::open_native_file(path);
        if (!file.read || file.size > UINT32_MAX) return false;
        size = static_cast<std::uint32_t>(file.size);
        return true;
    }

    void read(std::uint64_t offset, void *out, std::size_t n) const {
        disc::read_native_file(file, offset, out, n);
    }
};

}
}
