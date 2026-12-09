#pragma once

#include "at1_resource_identity.hpp"
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string_view>

namespace at1::battle_materials {
enum class Atlas : unsigned { names, headings, commands };
struct Sheet {
    std::string_view path;
    unsigned psm, width_bits, height_bits;
};
inline constexpr std::array sheets{
    Sheet{"res/TIM/battle/AT_BATTLE.tm2", 0x13, 8, 7},
    Sheet{"res/TIM/battle/AT_BATTLE2.tm2", 0x13, 7, 7},
    Sheet{"res/TIM/battle/AT_RING_MOJI.tm2", 0x14, 7, 8},
};
inline constexpr std::string_view container = "fpack/battle.fp";

struct Slot { Atlas atlas; unsigned x, y, width, height; };
inline constexpr unsigned commands = 0, names = 10, headings = 18, stats = 19;
// Original 20-byte sprite records at 49de30, 49d970, 49e118, 49da10, and 49da24.
inline constexpr std::array<Slot, 21> slots = [] {
    std::array<Slot, 21> out{};
    for (unsigned i = 0; i < 10; ++i)
        out[commands+i] = {Atlas::commands, 0, 23*i, 91, 23};
    for (unsigned i = 0; i < 8; ++i)
        out[names+i] = {Atlas::names, 54+64*(i/3), 22+18*(i%3), 64, 18};
    out[headings] = {Atlas::headings, 38, 63, 83, 40};
    out[stats] = {Atlas::names, 192, 85, 26, 14};
    out[stats+1] = {Atlas::names, 218, 85, 28, 14};
    return out;
}();

inline bool owns(unsigned slot, const resources::SourceAsset &asset) {
    if (slot >= slots.size() || asset.container != container || asset.asset_id.empty()) return false;
    const auto path = sheets[unsigned(slots[slot].atlas)].path;
    return asset.original_name.size() == path.size()+4 && asset.original_name.starts_with(path) &&
           asset.original_name.ends_with(".lzr");
}

// Cold-boot resources are immutable. Only the source/EE owner consults this
// receipt; a submitted caption retains its selected asset across later remounts.
inline std::atomic_bool battle_resource_served{false};
inline ps2::PublishedLease<resources::SourceCatalog> sources;

inline std::shared_ptr<const resources::SourceAsset> original(unsigned slot) {
    if(!battle_resource_served)return {};
    const auto catalog=sources.lease();
    if(!catalog)return {};
    for(const auto &asset:catalog->assets)
        if(owns(slot,asset))return {catalog,&asset};
    return {};
}
}
