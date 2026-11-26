#pragma once

#include "at1_native_ui.hpp"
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
inline constexpr unsigned commands = 0, names = 10, headings = 18, stats = 19, no_caption = ~0u;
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

inline unsigned caption(std::uint64_t tex0, unsigned u0, unsigned v0, unsigned u1, unsigned v1) {
    // Dimensions and format shortlist source candidates. The uploaded image and
    // latched CLUT must separately match the corresponding authenticated sheet.
    const unsigned psm = (tex0 >> 20) & 63u, w = (tex0 >> 26) & 15u, h = (tex0 >> 30) & 15u;
    for (unsigned i = 0; i < slots.size(); ++i) {
        const auto &s = slots[i];
        const auto &sheet = sheets[unsigned(s.atlas)];
        const bool index_format = psm == sheet.psm ||
            (sheet.psm == 0x13 && psm == 0x1b) ||
            (sheet.psm == 0x14 && (psm == 0x24 || psm == 0x2c));
        if (index_format && w == sheet.width_bits && h == sheet.height_bits &&
            u0 == s.x*16+8 && v0 == s.y*16+8 &&
            u1 == (s.x+s.width)*16+8 && v1 == (s.y+s.height)*16+8) return i;
    }
    return no_caption;
}

inline bool owns(unsigned slot, const resources::SourceAsset &asset) {
    if (slot >= slots.size() || asset.container != container || asset.asset_id.empty()) return false;
    const auto path = sheets[unsigned(slots[slot].atlas)].path;
    return asset.original_name.size() == path.size()+4 && asset.original_name.starts_with(path) &&
           asset.original_name.ends_with(".lzr");
}

// This is NOT a retail source proof. It describes only an already admitted
// localization-layer replacement of the complete shipped AT_RING_MOJI
// atlas. Use it to select the prepared native command *instead of* that
// selected DDS, never to admit a new original asset or a foreign sprite.
// The three exact image+CLUT keys are the T4/T4HL/T4HH manifest rows.
inline bool localized_command_slot(unsigned slot,std::string_view selected_key,
                                   unsigned source_width,unsigned source_height) {
    if(slot>=names || source_width!=128 || source_height!=256)return false;
    constexpr std::string_view keys[]{
        "dac1a02e5ffabe03-4514c7b761160214-000021d4",
        "3de99bceacf70448-4514c7b761160214-000021e4",
        "3de99bceacf70448-4514c7b761160214-000021ec",
    };
    for(auto key:keys)if(selected_key==key)return true;
    return false;
}

struct Materials {
    std::array<native_ui::Canvas, slots.size()> rows;
    const native_ui::Canvas *find(unsigned slot) const {
        if (slot >= rows.size()) return nullptr;
        const auto &c = rows[slot];
        const auto &s = slots[slot];
        return c.width == s.width && c.height == s.height && native_ui::valid(c) &&
            !c.glyph_mode && !c.sprite_state && !c.textured_state ? &c : nullptr;
    }
};
// Each process may opt in at cold boot. Resource delivery arms the graphics
// observer before the first battle TIM2 image is passed to its retail consumer.
inline bool requested(std::string_view catalog,std::string_view table,
                      std::string_view names,std::string_view commands,
                      std::string_view headings,std::string_view stats) {
    return !catalog.empty() && (!table.empty() || names=="1" || commands=="1" ||
                                headings=="1" || stats=="1");
}
inline std::atomic_bool active{false}, battle_resource_served{false};
#if defined(__cpp_lib_atomic_shared_ptr) && __cpp_lib_atomic_shared_ptr >= 201711L
inline std::atomic<std::shared_ptr<const resources::SourceCatalog>> sources;
inline std::atomic<std::shared_ptr<const Materials>> materials;
#else
inline std::shared_ptr<const resources::SourceCatalog> sources;
inline std::shared_ptr<const Materials> materials;
#endif
}
