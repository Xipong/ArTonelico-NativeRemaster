#pragma once
#include "at1_native_ui.hpp"
#include "ps2/cpu.hpp"
#include <array>
#include <filesystem>
#include <span>
#include <string>

namespace ps2::at1_texture_labels {
struct Source {
    std::uint32_t sprite;
    std::array<std::uint8_t, 20> bytes;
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
// Explicit owner-selected caption font, before the first EE hook. No implicit
// adoption of the System page's provisional M PLUS provider. Absent => sprite.
// V1 glyph tiles are the shared 24px alpha4 contract; source_em is their actual em.
// V2 owns its embedded dense ASCII/RU provider and does NOT need this callback.
bool install_font(at1::native_ui::Raster, unsigned source_em);
// Quarantined: the old high-level seam bypassed resource residency accounting
// and textured GS poststate, and introduced a new flush/yield. Keep original
// draw until a downstream, state-equivalent consumer replaces this contract.
inline constexpr bool draw_contract_verified = false;
// Real kind0 118b58 / kind1 116690 decoded-widget seams. 0=original,
// 1=perform original 10694c flush and resume the SAME seam, 2=accepted canvas,
// continue at original 118b90. Kind1 retains original half-width centering.
// Uses only callee-saved original frame values; no pending host/guest draw.
int draw(Cpu &, const Binding &, std::uint32_t seam);
// Called only after original 1147e8 has completed resource preparation and
// packet construction. False leaves the original packet completely intact.
// Quarantined: removing a prepared packet also suppresses the later original
// DMA flush and packet-bank transition. Preserve that lifecycle before admission.
inline constexpr bool packet_contract_verified = false;
// Source-bound scratchpad consumer only; explicit battle name/command opt-in
// is still required. Unsafe rollback/direct seams above remain disabled.
inline constexpr bool scratch_packet_contract_verified = true;
bool draw_packet(Cpu &, const Binding &);
struct Counters { std::uint64_t loaded{}, matched{}, submitted{}, refused{}, layout_refused{}, font_glyphs{}, prepared{}; };
Counters counters();
}
