#pragma once

#include <array>
#include <cstdint>
#include "at1_native_ui.hpp"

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
enum class Command : std::uint32_t {
    begin, resolution, fullscreen, fps, cursor, scale, apply, cancel, advanced, basic, present_mode, frame_latency, audio_mode, audio, background_audio, audio_buffer, audio_output
};
inline constexpr bool navigation_command(Command c) {return c==Command::advanced||c==Command::basic||c==Command::audio;}
inline constexpr std::array<Command,5> row_commands(bool advanced,bool audio=false) {
    if(audio)return {Command::audio_mode,Command::background_audio,Command::audio_buffer,Command::audio_output,Command::basic};
    return advanced?std::array{Command::cursor,Command::scale,Command::present_mode,Command::frame_latency,Command::basic}
                   :std::array{Command::resolution,Command::fullscreen,Command::fps,Command::advanced,Command::audio};
}
struct HostRequest { std::uint64_t id{}; Command command{}; int step = 1; };
struct HostView {
    bool available = false, preview = false, recovery = false;
    int width = 0, height = 0, fps = 60, cursor = 100, scale = 1;
    bool fullscreen = false;
    bool advanced = false, audio = false;
    int present_mode = 0, frame_latency = 0;
    int audio_mode = -1; // 0 adaptive, 1 direct, -1 unknown
    int audio_background = -1, audio_buffer = 1024;
    bool audio_output_default=true;
    std::array<char,31> audio_output_name{}; // printable ASCII preview, exact UTF-8 stays host-owned
    // Original game text owns its horizontal compensation in widescreen.
    // Native glyph pages use that same affine transform and exact coverage.
    bool widescreen = false;
    // Host status protocol is printable ASCII. The page lowers it to verified
    // original fullwidth bank-0 glyph pairs; raw ASCII is native control syntax.
    // UTF-8/Russian needs an authenticated translated-font lifetime, not a cast.
    // Native display is bounded to 30 glyphs; longer diagnostics are truncated.
    std::array<char, 96> note{};
};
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
};
// EE-owned immutable native PC glyph-row geometry. Only the common render
// ACK coordinator may promote a collected image to an interactive surface.
struct RootTarget {
    bool shown{};
    std::array<int,4> bounds16{}; // exact XYZ16 output, after source transforms
    std::array<std::uint8_t,228> source{}; // widget + its original sprite descriptor
    std::uint64_t tex0{};
    bool operator==(const RootTarget &) const = default;
};
struct PointerSnapshot {
    std::uint64_t generation{}, frame{}, viewport{}, epoch{};
    std::uint32_t owner{}, header{};
    bool wide{}, root{}, advanced{}, audio{};
    std::array<RootTarget,20> original{};
    std::array<std::array<int,4>,7> bounds{}; // exact quarter-pixel screen edges
    std::array<std::array<std::uint8_t,61>,7> text{};
};
bool pointer_live();
bool pointer_collect(std::uint64_t frame, std::uint64_t viewport, PointerSnapshot &);
bool pointer_present(const PointerSnapshot &, std::uint64_t surface);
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
