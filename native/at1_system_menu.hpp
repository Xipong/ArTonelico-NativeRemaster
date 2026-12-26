#pragma once
#include "at1_screen_source.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include "at1_native_ui.hpp"
#include "at1_settings_types.hpp"
#include "at1_pc_settings_scene.hpp"

namespace ps2 { struct Cpu; }
namespace at1::pc_settings_text { class Catalog; }

namespace at1::system_menu {
// A recovered six-row game widget model. No CPU, guest addresses, GS state or
// host settings transaction is needed to prepare these display values.
struct MeterLayout {
    std::uint32_t setting, baseline_offset, baseline, fill_offset,
                  origin_offset, knob_offset, value_offset;
};
struct Layout {
    std::array<std::uint32_t, 3> choices;
    std::array<MeterLayout, 2> meters;
    std::array<std::uint32_t, 2> modes;
    std::uint32_t stride, visibility_offset, extent, divisor;
    std::int32_t knob_bias;
};

// Compiled once from the admitted System template. This is an immutable paint
// recipe; the six original handlers continue to own the selector and settings.
// Rectangles and sprite order have one owner for both drawing and pointer hits.
enum class PaintKind : std::uint8_t { sprite, mirror, stretch, panel, bezel, value, number };
enum class ValueKind : std::uint8_t { fixed, fill, knob };
struct Element {
    PaintKind kind{};
    ::at1::pc_settings::Rect rect{}, hit{};
    std::uint32_t source{};
    std::uint16_t first_sprite{}, sprite_count{};
    std::int8_t selected_row=-1, variant_setting=-1, value_setting=-1, target=-1;
    ValueKind value{};
};
struct Skin {
    std::span<const Element> elements;
    std::span<const ::at1::pc_settings::Sprite> sprites;
    std::array<std::array<std::uint32_t,2>,3> choices{};
    std::uint32_t extent{}, divisor{};
    std::int32_t knob_bias{};
    std::uint32_t numeric_font{};
};

}

namespace ps2::at1_system_menu {
// Emitted into the actual AOT unit by the checked UI instrumenter. The profile
// owns version bindings; this adapter contains no retail VA or texture ID.
struct Binding {
    std::uint32_t entry, continuation, global_pointer, owner_bytes,
                  caller_stack_bytes, selected_offset, widgets, widget_bytes,
                  settings, selection_table, arrow_table, instruction_budget;
    std::array<std::uint32_t, 3> choice_tables;
    at1::system_menu::Layout layout;
};
void prepare(Cpu &, const Binding &);
void resume_widgets(Cpu &, const Binding &);

// Narrow, asynchronous UI-thread seam. The EE worker never calls SDL or writes
// an INI. Host takes each request once and completes it after using its existing
// settings transaction (including preview, keep, cancel and focus-loss rollback).
// No host publication => the original six-row menu, with no stack extension.
// One inventory owns host routing and input policy. IDs cross the asynchronous
// page boundary. Unknown requests are rejected before changing settings.
enum class CommandRoute : std::uint8_t {
    unavailable, player, navigation, audio, language, walls, soundtrack, controls, packs, window
};
enum class CommandInput : std::uint8_t { adjustment, activation, navigation };
struct CommandDescriptor {
    Command command;
    CommandRoute route;
    CommandInput input=CommandInput::adjustment;
    Section target = Section::main;
};
inline constexpr std::array command_dispatch{
    CommandDescriptor{Command::begin, CommandRoute::player, CommandInput::activation},
    CommandDescriptor{Command::resolution, CommandRoute::player},
    CommandDescriptor{Command::fullscreen, CommandRoute::player},
    CommandDescriptor{Command::fps, CommandRoute::player},
    CommandDescriptor{Command::cursor, CommandRoute::player},
    CommandDescriptor{Command::render_percent, CommandRoute::player},
    CommandDescriptor{Command::apply, CommandRoute::player, CommandInput::activation},
    CommandDescriptor{Command::cancel, CommandRoute::player, CommandInput::activation},
    CommandDescriptor{Command::advanced, CommandRoute::navigation, CommandInput::navigation, Section::game},
    CommandDescriptor{Command::basic, CommandRoute::navigation, CommandInput::navigation},
    CommandDescriptor{Command::audio, CommandRoute::navigation, CommandInput::navigation, Section::audio},
    CommandDescriptor{Command::background_audio, CommandRoute::audio},
    CommandDescriptor{Command::audio_output, CommandRoute::audio},
    CommandDescriptor{Command::display, CommandRoute::navigation, CommandInput::navigation, Section::display},
    CommandDescriptor{Command::aspect, CommandRoute::player},
    CommandDescriptor{Command::language, CommandRoute::language},
    CommandDescriptor{Command::wall_textures, CommandRoute::walls},
    CommandDescriptor{Command::soundtrack, CommandRoute::soundtrack},
    CommandDescriptor{Command::controls, CommandRoute::controls, CommandInput::navigation},
    CommandDescriptor{Command::key_edit, CommandRoute::controls, CommandInput::activation},
    CommandDescriptor{Command::key_page, CommandRoute::controls, CommandInput::navigation},
    CommandDescriptor{Command::key_save, CommandRoute::controls, CommandInput::activation},
    CommandDescriptor{Command::controls_back, CommandRoute::controls, CommandInput::navigation},
    CommandDescriptor{Command::packs, CommandRoute::packs, CommandInput::navigation},
    CommandDescriptor{Command::packs_back, CommandRoute::packs, CommandInput::navigation},
    CommandDescriptor{Command::choose_textures, CommandRoute::packs, CommandInput::activation},
    CommandDescriptor{Command::clear_textures, CommandRoute::packs, CommandInput::activation},
    CommandDescriptor{Command::choose_music, CommandRoute::packs, CommandInput::activation},
    CommandDescriptor{Command::clear_music, CommandRoute::packs, CommandInput::activation},
    CommandDescriptor{Command::finish, CommandRoute::player, CommandInput::activation},
    CommandDescriptor{Command::quit_to_desktop, CommandRoute::window, CommandInput::activation},
};
static_assert([] {
    for(std::size_t i=0;i<command_dispatch.size();++i)
        if (static_cast<std::uint32_t>(command_dispatch[i].command) != i) return false;
    return true;
}(), "Every command must have one descriptor in enum order");
static_assert(command_dispatch.size() == static_cast<std::size_t>(Command::quit_to_desktop) + 1);
inline constexpr const CommandDescriptor *command_descriptor(Command c) {
    const auto id=static_cast<std::uint32_t>(c);
    return id<command_dispatch.size()
        ? &command_dispatch[id] : nullptr;
}
inline constexpr CommandRoute command_route(Command c) {
    const auto *entry=command_descriptor(c);
    return entry?entry->route:CommandRoute::unavailable;
}
inline constexpr bool navigation_command(Command c) {
    const auto *entry=command_descriptor(c);
    return entry && entry->input==CommandInput::navigation;
}
inline constexpr bool adjustment_command(Command c) {
    const auto *entry=command_descriptor(c);
    return entry && entry->input==CommandInput::adjustment;
}
// Borderless desktop mode does not have a selectable display resolution.
inline constexpr bool setting_enabled(Command c, bool fullscreen) {
    return c != Command::resolution || !fullscreen;
}
struct HostRequest {
    std::uint64_t id{};
    Command command{};
    int step = 1;
    // Keep and Retry share a command ID. Bind it to the originating transaction.
    bool preview{}, recovery{};
    bool operator==(const HostRequest &) const = default;
};

// A cold-start read-only catalog for authored PC labels. PC menus share
// the bundled glyph atlas prepared during window startup.
void host_set_pc_settings_text(::at1::pc_settings_text::Catalog);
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
    std::uint32_t native_list_caller{}, fade{};
    ::at1::system_menu::Skin root_skin{};
    std::uint32_t settings{};
    std::uint32_t title_wrapper_caller{}; // exact separately authenticated title Options origin
    ::at1::pc_settings::Skin pc_skin{}; // immutable authored sprite data
    std::uint32_t pc_origin_x{}; // original System pixel-wrapper anchor
    // Original Sound well: x, width, and caption insets. The instrumenter
    // binds these from the retail records; defaults support CPU-only fixtures.
    std::array<std::uint32_t,4> pc_help{142,262,10,10};
};
using ChromeSubmit = void (*)(Cpu &, std::span<const ::at1::pc_settings::ChromeSprite>);
inline std::atomic<ChromeSubmit> chrome_submitter{};
// Returns the registered descriptor that still needs its named source loader,
// or zero for an already constructed image / independently owned resource.
using ChromeColdDescriptor = unsigned (*)(unsigned texture);
inline std::atomic<ChromeColdDescriptor> chrome_cold_descriptor{};

// EE-owned immutable native PC control geometry. Only the common render
// ACK coordinator may promote a collected image to an interactive surface.
struct RootTarget {
    bool shown{};
    std::array<int,4> bounds16{}; // original XYZ16 packet, with source meter inset
    std::array<int,4> bounds64{}; // native displayed edges; populated only at publication
    bool operator==(const RootTarget &) const = default;
};
struct PreparedPage;
inline constexpr int pointer_units=96; // fine enough for the source fixed24 glyph pen
struct PointerSnapshot {
    std::uint64_t generation{}, frame{}, viewport{}, epoch{};
    std::uint64_t focus_frame{}; // first source frame with this focus in the current run
    std::uint32_t owner{}, header{}, exit_warning{};
    bool wide{}, root{};
    std::array<RootTarget,24> original{}; // labels, arrows, meters, and value panels
    std::array<std::array<int,4>,::at1::pc_settings::row_count> bounds{}; // screen edges in pointer_units per pixel
    std::array<std::array<int,4>,2> arrows{}; // shown wide child decrement/increment
    unsigned arrow_row = ::at1::pc_settings::row_count;
    std::shared_ptr<const PreparedPage> page; // same immutable owner as native captions
};
bool pointer_live();
// Consumes the source once, even if the submission queue has no free slot.
// The caller copies a valid snapshot before the next draw.
const PointerSnapshot *pointer_collect(std::uint64_t frame,std::uint64_t viewport,bool viewport_matches);
std::uint64_t recover_pointer_source(std::uint64_t frame,std::uint64_t displayed,std::uint64_t viewport,PointerSnapshot &);
bool pointer_present(const PointerSnapshot &, std::uint64_t surface,std::uint64_t equivalent_through=0);
// An acknowledged picture without a matching transform can still own keys.
bool navigation_present(const PointerSnapshot &);
void pointer_revoke();
void navigation_revoke(); // EE owner loss/reset, unlike an ordinary consumed click
void reset_pointer_timeline(); // EE: retire staged geometry, adjustments and navigation, not host settings
// Checked AOT calls are explicit control-flow edges, never c.pc-only observers.
void reserve_page(Cpu &, const PageBinding &); // before original wrapper prologue
void initialize_page(Cpu &, const PageBinding &); // after real selector initializer
std::uint32_t mouse_pressed(Cpu &, const PageBinding &, std::uint32_t original, std::uint32_t tested_mask);
bool update_page(Cpu &, const PageBinding &); // true => original update epilogue
bool prepare_page(Cpu &, const Binding &, const PageBinding &);
void decorate_page(Cpu &, const PageBinding &); // after real preparation
void release_page(Cpu &, const PageBinding &); // after original stack restoration
// Actual list consumer, after the original owner animation and pixel->fixed
// transform. Two completes the native page slot; zero leaves a foreign list.
// A renderer refusal after ownership is fatal.
int draw_native_list(Cpu &, const PageBinding &);
// Before the native draw, request at most one cold atlas from the original
// named resource owner. The AOT continuation re-enters this same source seam.
bool prepare_native_list_texture(Cpu &, const PageBinding &);
std::uint32_t mouse_level(Cpu &,const PageBinding &,std::uint32_t,unsigned);
// Select one complete glyph provider per page: the authenticated caption atlas
// or the bundled Windows GDI family.
void prepare_pc_font(const std::filesystem::path &root);
const ::at1::native_ui::Glyph *bundled_pc_glyph(char32_t);
bool rasterize_pc_glyph(char32_t, ::at1::native_ui::Glyph &);
}
