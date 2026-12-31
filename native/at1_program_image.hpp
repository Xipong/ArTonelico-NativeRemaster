#pragma once
// Installed form of SLPS-25604. Keep paths out of the file: only the pinned
// placement table can direct bytes from a named bank to the program image.
#include "at1_sha256.hpp"
#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace at1::program_image {
inline constexpr char memory_path[] = "system/memory.at1data";
inline constexpr char resource_index_path[] = "system/resources.at1index";
inline constexpr std::string_view banks[]{memory_path, resource_index_path, "system/disc.at1meta",
    "fonts/retail.at1font", "database/skills.at1db", "database/enemies.at1db", "database/crystals.at1db",
    "database/songs.at1db", "database/items.at1db", "database/cards.at1db", "database/recipes.at1db",
    "localization/ja/ui.at1strings"};

// The caller supplies its own no-follow opens and authenticates the resulting
// logical bytes against the original disc identity before publishing them.
inline std::vector<std::uint8_t> restore(auto read) {
    constexpr std::size_t limit = 64u << 20, prefix = 16, stride = 12;
    auto memory = read(memory_path, limit + prefix);
    if (memory.size() < prefix || std::memcmp(memory.data(), "AT1MEM01", 8))
        throw std::runtime_error("invalid native program image");
    const auto word = [&](std::size_t at) {
        const auto *p = memory.data() + at;
        return std::uint32_t(p[0]) | std::uint32_t(p[1]) << 8 |
               std::uint32_t(p[2]) << 16 | std::uint32_t(p[3]) << 24;
    };
    const auto size = word(8), count = word(12);
    if (!size || size > limit || count > (memory.size() - prefix) / stride)
        throw std::runtime_error("invalid program image dimensions");
    // Unpartitioned fixtures still carry the native header. They cannot stand
    // in for the retail program, even with its complete payload appended.
    if (size != 9'974'324) {
        if (count || memory.size() != prefix + size) throw std::runtime_error("invalid flat program image");
        return {memory.begin() + prefix, memory.end()};
    }
    const auto header = prefix + count * stride;
    // tools/program_image.py owns all offsets, counts and record widths. Pin
    // the encoded native schema rather than maintaining a second table here.
    if (identity::hex(identity::sha256(std::span(memory).first(header))) !=
        "791a1ecc7cc7ae882bea51542de7462d2065f94bb3ee9f344db79ea888b7a526")
        throw std::runtime_error("unsupported program image layout");
    std::array<std::size_t, std::size(banks)> sizes{};
    std::size_t payload = size;
    for (auto pos = prefix; pos < header; pos += stride) {
        sizes.at(word(pos)) += word(pos + 8);
        payload -= word(pos + 8);
    }
    if (memory.size() != header + payload) throw std::runtime_error("program memory size mismatch");
    std::vector<std::uint8_t> image(size);
    std::size_t cursor = 0, at = header;
    for (auto pos = prefix; pos < header; pos += stride) {
        const auto offset = word(pos + 4);
        std::memcpy(image.data() + cursor, memory.data() + at, offset - cursor);
        at += offset - cursor;
        cursor = offset + word(pos + 8);
    }
    std::memcpy(image.data() + cursor, memory.data() + at, size - cursor);
    for (std::size_t i = 1; i < sizes.size(); ++i) {
        const auto data = read(banks[i], sizes[i]);
        if (data.size() != sizes[i]) throw std::runtime_error("program bank size mismatch");
        std::size_t start = 0;
        for (auto pos = prefix; pos < header; pos += stride) {
            if (word(pos) != i) continue;
            const auto length = word(pos + 8);
            std::memcpy(image.data() + word(pos + 4), data.data() + start, length);
            start += length;
        }
    }
    return image;
}
} // namespace at1::program_image
