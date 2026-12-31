#pragma once
#include "at1_native_ui.hpp"
#include "at1_screen_source.hpp"
#include "ps2/cpu.hpp"
#include <array>
#include <filesystem>
#include <span>
#include <string>

namespace ps2::at1_texture_labels {
enum class CaptionStyle : std::uint8_t {
    menu, status_gradient, status_neutral, system_option, save_empty, formation, shop_category, shop_page,
    command, heading, stat, map_place, map_selected, map_town, result_name, result_recovery, enemy_name,
    charge_harmony, charge_boost, charge_level, charge_multiplier, turn_marker, tint_mask,
    song_page, song_level, song_total, battle_total,
};
enum class SiblingOwner : std::uint8_t { none, item_sheet_counter };
struct SiblingAnchor {
    SiblingOwner owner=SiblingOwner::none;
    std::uint16_t width{},gap{};
};
struct Source {
    std::uint32_t sprite;
    std::array<std::uint8_t, 20> bytes;
    CaptionStyle paint = CaptionStyle::menu;
    bool resident_ink = false;
    SiblingAnchor sibling{};
    std::uint16_t preserve_top{}; // rows of original artwork before the System caption
};
struct Guard { std::uint32_t address; std::span<const std::uint8_t> bytes; };
// Generated only from the pinned actual ELF/profile, never supplied by a label
// package. Lifetime is static AOT storage. No guest pointer survives a yield.
struct Binding {
    std::uint32_t global_pointer;
    std::array<std::uint8_t, 32> elf_sha256, profile_sha256;
    std::span<const Source> sources;
    std::span<const Guard> guards;
    bool shared_title_layout = false;
};
// The pinned AOT publishes its read-only binding before main. Cold boot may
// prepare its CPU art after ELF load, without publishing a guest draw.
inline constinit const Binding *startup_binding = nullptr;
void prepare_selected_catalog();
// Only the explicit PS2_AT1_NATIVE_LABELS path is read; empty means original.
// Public for the same source-bound CPU contract, not a second configuration lane.
bool load_catalog(const std::filesystem::path &, const Binding &, std::string &error);
bool state_requires_cold_boot();
// EE-owner preflight only: absent is the zero digest; requested but unverified
// is not checkpointable. Prepared pixels and immutable font data stay live.
bool checkpoint_identity(std::array<std::uint8_t, 32> &digest);
// Completed native sprite values at the authenticated source writer. The
// prepared replacement occupies this draw's ordered renderer slot.
bool draw_source(Cpu &,const Binding &,screen_source::Draw &);
bool draw_stretched_source(Cpu &,const Binding &,screen_source::Draw &);
// The admitted native System page already owns the immutable sprite recipe.
// Reuse its selected caption image without manufacturing a guest widget frame.
bool draw_system_source(Cpu &,std::uint32_t sprite,screen_source::Draw &);
// Only occupied native System captions extend the matching label hit box.
// Remains null for the unlocalized skin and the standalone menu fixture.
struct SystemCaption { unsigned width{}, preserve_top{}; };
inline constinit SystemCaption (*system_caption)(std::uint32_t sprite) = nullptr;
// The slot carousel publishes via the native projected strip writer.
using ProjectedSaveCaption = void (*)(Cpu &,const Binding &,screen_source::Draw &);
inline constinit ProjectedSaveCaption projected_save_caption = nullptr;
// The centered type-22 charge run uses the same resident ink as its percent sign.
using ChargeGlyph = void (*)(Cpu &, unsigned glyph, screen_source::Draw &);
inline constinit ChargeGlyph charge_glyph = nullptr;
struct Counters { std::uint64_t loaded{}, matched{}, submitted{}, refused{}, layout_refused{}, font_glyphs{}, prepared{}; };
Counters counters();
}
