#pragma once

#include "ps2/disc.hpp"
#include "ps2/os.hpp"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace disc_fixture {
// Test-only callback source. The fixture, not the native path mount, opens
// the synthetic ISO. This exercises the same API used by the Web host.
inline bool open_callback(const std::string &path) {
    std::ifstream file(ps2::os::path(path), std::ios::binary);
    if (!file) return false;
    std::vector<char> bytes(std::istreambuf_iterator<char>{file}, {});
    const auto size = bytes.size();
    return ps2::disc::open("in-memory fixture", size, [bytes = std::move(bytes)](std::uint64_t offset, void *out, std::size_t count) {
        if (offset >= bytes.size()) return std::size_t{0};
        count = std::min<std::size_t>(count, bytes.size() - offset);
        std::memcpy(out, bytes.data() + offset, count);
        return count;
    });
}

inline void truncate_payload(const std::filesystem::path &layout, std::uint64_t size) {
    std::filesystem::resize_file(layout.parent_path() / "tail.bin", size);
}
}
