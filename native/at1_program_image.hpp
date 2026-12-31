#pragma once
// Installed form of SLPS-25604. Keep paths out of the file: only the pinned
// placement table can direct bytes from a named bank to the program image.
#include "at1_sha256.hpp"
#include "ps2/program_banks.hpp"
#include <cstdint>
#include <span>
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
    return ps2::ee::restore_banks(read, banks, "AT1MEM01", 0, [](std::span<const std::uint8_t> header) {
        // A flat fixture may never substitute for the retail program.
        if (header.size() == ps2::ee::bank_format::prefix)
            return ps2::ee::bank_format::word(header, 8) != 9'974'324;
        // tools/program_image.py owns the placement table. Pin its encoding.
        return identity::hex(identity::sha256(header)) ==
            "791a1ecc7cc7ae882bea51542de7462d2065f94bb3ee9f344db79ea888b7a526";
    });
}
} // namespace at1::program_image
