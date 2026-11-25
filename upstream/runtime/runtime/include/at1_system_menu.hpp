#pragma once

#include <array>
#include <cstdint>
#include "at1_native_ui.hpp"
#include "at1_pc_settings_model.hpp"

namespace ps2 { struct Cpu; }

namespace at1::system_menu {
// A recovered six-row game widget model. No CPU, guest addresses, GS state or
// host settings transaction is needed to prepare these display values.
struct MeterLayout {
    std::uint32_t setting, baseline_offset, baseline, fill_offset,
                  origin_offset, knob_offset, value_offset;
};
struct Layout {
    std::array<std::uint32_t, 6> selection, arrows;
    std::array<std::uint32_t, 3> choices;
    std::array<MeterLayout, 2> meters;
    std::array<std::uint32_t, 2> modes;
    std::uint32_t stride, visibility_offset, extent, divisor;
    std::int32_t knob_bias;
};
struct Values {
    std::uint32_t selected;
    std::array<std::uint32_t, 3> choices;
    std::array<std::uint32_t, 2> levels, origins;
    std::uint16_t mode;
};
struct Prepared {
    std::array<std::uint16_t, 6> visibility;
    std::array<std::uint32_t, 3> choices;
    std::array<std::uint32_t, 2> levels, fills;
    std::array<std::uint16_t, 2> knobs;
    std::uint16_t mode;
};
// The checked layout has a nonzero divisor; the admitted levels are 0..divisor.
Prepared prepare(const Layout &, const Values &);
}

namespace ps2::at1_system_menu {
// Emitted into the actual AOT unit by the checked UI instrumenter. The profile
// owns version bindings; this adapter contains no retail VA or texture ID.
struct Binding {
    std::uint32_t entry, continuation, global_pointer, owner_bytes,
                  caller_stack_bytes, selected_offset, widgets, widget_bytes,
                  settings, selection_table, arrow_table, instruction_budget;
    std::array<std::uint32_t, 3> choice_tables;
    std::array<std::array<std::uint32_t, 2>, 3> choice_sources;
    at1::system_menu::Layout layout;
};
// True returns to the checked original caller; false is a byte-preserving
// fallthrough to the complete original AOT function, including its preemption.
bool prepare(Cpu &, const Binding &);

// Narrow, asynchronous UI-thread seam. The EE worker never calls SDL or writes
// an INI. Host takes each request once and completes it after using its existing
// settings transaction (including preview, keep, cancel and focus-loss rollback).
// No host publication => the original six-row menu, with no stack extension.
// Value 34 was the retired PC volume command; never reinterpret it on restore.
enum class Command : std::uint32_t {
    begin, resolution, fullscreen, fps, cursor, render_percent, apply, cancel, advanced, basic, present_mode, frame_latency, audio_mode, audio, background_audio, audio_buffer, audio_output, display, aspect, language, wall_textures, soundtrack, controls, key_edit, key_page, key_save, controls_back, packs, packs_back, choose_textures, clear_textures, choose_music, clear_music, audio_levels, interpolation_hz=35
};
inline constexpr bool navigation_command(Command c) {return c==Command::audio_levels||c==Command::advanced||c==Command::basic||c==Command::audio||c==Command::display||c==Command::controls||c==Command::key_page||c==Command::controls_back||c==Command::packs||c==Command::packs_back;}
inline constexpr bool adjustment_command(Command c) {
    return !navigation_command(c) && c!=Command::choose_textures && c!=Command::clear_textures &&
        c!=Command::choose_music && c!=Command::clear_music && c!=Command::key_edit;
}
inline constexpr std::array<Command,5> row_commands(bool advanced,bool audio=false,bool walls_available=false,bool soundtrack_available=false,bool controls=false,bool packs=false,bool packs_available=false,bool audio_levels=false) {
    if(audio_levels)return {Command::audio_buffer,soundtrack_available?Command::soundtrack:Command::basic,Command::audio_mode,Command::background_audio,Command::audio};
    if(packs)return {Command::choose_textures,Command::clear_textures,Command::choose_music,Command::clear_music,walls_available?Command::wall_textures:Command::packs_back};
    if(controls)return {Command::key_edit,Command::key_edit,Command::key_edit,Command::key_edit,Command::key_page};
    // The two existing page identity bits also key the presented mouse ticket.
    if(advanced&&audio)return {Command::aspect,Command::render_percent,Command::advanced,Command::language,packs_available?Command::packs:Command::basic};
    if(audio)return {Command::basic,Command::audio_mode,Command::background_audio,Command::audio_output,Command::audio_levels};
    return advanced?std::array{Command::cursor,Command::interpolation_hz,Command::present_mode,Command::frame_latency,Command::controls}
                   :std::array{Command::resolution,Command::fullscreen,Command::fps,Command::display,Command::audio};
}
struct HostRequest { std::uint64_t id{}; Command command{}; int step = 1; };

// A cold-start read-only catalog for authored PC labels. The fallback
// rasterizer belongs to the host UI and supplies its independent ASCII bitmap.
void host_set_pc_settings_text(::at1::pc_settings_text::Catalog, ::at1::native_ui::Raster fallback);
void host_publish(const HostView &);
bool host_take(HostRequest &);
bool host_complete(const HostRequest &, const HostView &, bool accepted);
// Host must cancel its preview before reset/cold boot/quickload. Invalidates
// outstanding replies, so a restored guest page cannot replay a stale command.
void host_reset();

struct PageBinding {
    std::uint32_t global_pointer, owner_bytes, stack_floor, wrapper_caller, wrapper_return_offset,
                  init_continuation, init_caller, update_continuation, update_caller,
                  prepare_continuation, selector_offset, selected_offset,
                  rows_offset, flags_offset, input, widgets, widget_bytes;
    std::uint32_t native_list_resume{}, native_list_caller{}, fade{};
    std::array<std::uint8_t, 48> text_widget;
    std::array<std::uint32_t,6> root_label_indices{};
    std::array<std::uint8_t,288> root_label_widgets{};
    std::array<std::uint8_t,120> root_label_sprites{};
    std::array<std::uint32_t,12> root_arrow_indices{};
    std::array<std::uint8_t,576> root_arrow_widgets{};
    std::array<std::uint8_t,240> root_arrow_sprites{};
    std::array<std::uint32_t,2> root_meter_indices{};
    std::array<std::uint8_t,96> root_meter_widgets{};
    std::array<std::uint8_t,360> root_meter_sprites{};
    std::array<std::uint32_t,8> root_meter_layout{}; // central width/height, value origin delta, extent
    std::uint32_t settings{};
    std::uint32_t title_wrapper_caller{}; // exact separately authenticated title Options origin
    std::array<std::uint8_t,240> pc_chrome{}; // retail plate, selection, bezel, left/right arrows
    std::uint32_t pc_origin_x{}; // original System pixel-wrapper anchor
    // Original Sound well: x, width, and caption insets. The instrumenter
    // binds these from the retail records; defaults support CPU-only fixtures.
    std::array<std::uint32_t,4> pc_help{142,262,10,10};
    // Sound frame's original atlas UVs, split for the type-11 nine-slice.
    std::array<std::uint8_t,180> pc_help_frame{};
};
// EE-owned immutable native PC control geometry. Only the common render
// ACK coordinator may promote a collected image to an interactive surface.
struct RootTarget {
    bool shown{};
    std::array<int,4> bounds16{}; // original XYZ16 packet, with source meter inset
    std::array<int,4> bounds64{}; // native displayed edges; populated only at publication
    std::array<std::uint8_t,228> source{}; // widget + its original sprite descriptor
    std::uint64_t tex0{};
    bool operator==(const RootTarget &) const = default;
};
inline constexpr int pointer_units=96; // exact fixed24 glyph pen after 3/4 X affine
struct PointerSnapshot {
    std::uint64_t generation{}, frame{}, viewport{}, epoch{};
    std::uint32_t owner{}, header{};
    bool wide{}, root{}, advanced{}, audio{}, audio_levels{}, walls_available{}, soundtrack_available{}, controls{}, packs{}, packs_available{};
    unsigned controls_page{};bool key_capture{};
    std::array<RootTarget,20> original{};
    std::array<std::array<int,4>,7> bounds{}; // screen edges in pointer_units per pixel
    std::array<std::array<int,4>,2> arrows{}; // shown wide child decrement/increment
    unsigned arrow_row = ::at1::pc_settings::row_count;
    std::array<std::array<std::uint8_t,61>,7> text{};
};
bool pointer_live();
bool pointer_collect(std::uint64_t frame, std::uint64_t viewport, PointerSnapshot &);
bool pointer_present(const PointerSnapshot &, std::uint64_t surface, bool source_classic = false);
void pointer_revoke();
void navigation_revoke(); // EE owner loss/reset, unlike an ordinary consumed click
// Checked AOT calls are explicit control-flow edges, never c.pc-only observers.
void reserve_page(Cpu &, const PageBinding &); // before original wrapper prologue
void initialize_page(Cpu &, const PageBinding &); // after real selector initializer
std::uint32_t mouse_pressed(Cpu &, const PageBinding &, std::uint32_t original, std::uint32_t tested_mask);
bool update_page(Cpu &, const PageBinding &); // true => original update epilogue
bool prepare_page(Cpu &, const Binding &, const PageBinding &);
void decorate_page(Cpu &, const PageBinding &); // after real preparation
void release_page(Cpu &, const PageBinding &); // after original stack restoration
// Actual list consumer, after the original owner animation and pixel->fixed
// transform. 1 asks the AOT edge to flush the guest DMA buffer and resume this
// same real label; 2 commits a native replacement; 0 keeps the original list.
int draw_native_list(Cpu &, const PageBinding &);
void observe_root_sprite(Cpu &, const PageBinding &);
void observe_root_arrow(Cpu &, const PageBinding &);
void observe_root_meter(Cpu &, const PageBinding &);
std::uint32_t mouse_level(Cpu &,const PageBinding &,std::uint32_t,unsigned);
// Complete authenticated Rodin atlas when available; otherwise the bundled
// Windows GDI family. Never substitute an individual missing character.
bool rasterize_pc_glyph(char32_t, ::at1::native_ui::Glyph &);
}
