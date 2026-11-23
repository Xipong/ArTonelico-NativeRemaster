#pragma once

#include <array>
#include <cstdint>
#include <span>

namespace at1::dxc_precompiled {
using Digest = std::array<std::uint8_t, 32>;

struct Entry {
    Digest key;
    std::span<const std::uint8_t> blob;
    Digest sha256;
};

// The generated at1_dxc_precompiled_data.hpp supplies kCompilerSha256,
// kValidatorSha256 and kBytecodes, strictly sorted by key. The key is SHA-256
// over the v1 capsule wire format (not a native struct): NUL-terminated tag,
// uint32le encoding, uint64le source size, source bytes, uint32le argc, then
// uint64le UTF-16 code-unit count and UTF-16LE bytes for each ordered argument.
// Vendor identity is a separate mandatory gate on the whole table.
inline constexpr char kKeyTag[] = "at1-owned-private-dxc-capsule-v1";
inline constexpr std::size_t kMaxBlobSize = 2u << 20;

constexpr bool sorted_unique(std::span<const Entry> entries) noexcept {
    for (std::size_t i = 1; i < entries.size(); ++i)
        if (!(entries[i - 1].key < entries[i].key)) return false;
    return true;
}
} // namespace at1::dxc_precompiled
