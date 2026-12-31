#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <utility>

namespace at1::settings {
// Transaction outcomes cross the host/EE boundary as values. Display text is
// produced by the page model; no consumer infers state from an English label.
enum class StatusCode {
    none, diagnostic, preview, restored, saved, saved_restart, focus_reverted,
    timeout_reverted, save_conflict, capture, binding_cancelled, binding_saved,
    binding_reserved, binding_unsaved, picker_error, invalid_pack, open_audio,
    unavailable_soundtrack, open_packs, unavailable_walls, open_game,
    unavailable_language, unavailable_russian, open_display
};
struct StatusMessage {
    StatusCode code = StatusCode::none;
    std::string detail; // opaque diagnostics, never parsed as commands/status
    StatusMessage() = default;
    StatusMessage(StatusCode code, std::string detail = {}) : code(code), detail(std::move(detail)) {}
    void clear() { code=StatusCode::none;detail.clear(); }
    bool empty() const { return code==StatusCode::none; }
    bool operator==(const StatusMessage &) const = default;
};
}

namespace ps2::at1_system_menu {
enum class Section { main, display, game, audio, controls, packs };
enum class Command : std::uint32_t {
    begin, resolution, fullscreen, fps, cursor, render_percent, apply, cancel,
    advanced, basic, audio, background_audio, audio_output, display, aspect,
    language, wall_textures, soundtrack, controls, key_edit, key_page, key_save,
    controls_back, packs, packs_back, choose_textures, clear_textures, choose_music,
    clear_music, finish, quit_to_desktop
};
struct AudioOutputLabel {
    unsigned index{}, count{}; // index 0 for an unavailable named device
    std::array<char32_t,31> name{}; // display only; exact UTF-8 stays host-owned
    bool operator==(const AudioOutputLabel &) const = default;
};
struct HostView {
    bool available = false, preview = false, recovery = false;
    // These compare the draft to the last kept selection, not to the boot raster.
    bool save_for_restart = false, unchanged = false;
    int width = 0, height = 0, fps = 60, cursor = 100;
    // Actual fullscreen drawable, not the saved windowed restore size.
    int desktop_width = 0, desktop_height = 0;
    int render_percent = 100;
    bool next_widescreen = false, aspect_pending = false;
    bool language_managed = false, next_russian = false, language_pending = false, russian_available = false;
    // Display locale is a cold-start property, not the pending Language choice.
    bool japanese = false;
    bool walls_available = false, next_installed_walls = false, walls_pending = false;
    bool packs_available=false, texture_pack_set=false, music_pack_set=false, texture_pack_pending=false, music_pack_pending=false;
    bool soundtrack_available = false, next_installed_soundtrack = false, soundtrack_pending = false;
    bool fullscreen = false;
    Section section = Section::main;
    bool key_capture = false;
    unsigned controls_page = 0;
    // Consecutive parts of the same four actions use the existing page arrows.
    unsigned controls_part = 0, controls_parts = 1;
    unsigned binding_status_row = 0;
    struct KeyRow {
        unsigned action{};
        // Display only. The settings footer can show two 30-glyph lines.
        std::array<char,61> keys{};
        bool operator==(const KeyRow &) const = default;
    };
    std::array<KeyRow,4> key_rows{};
    int audio_background = -1;
    bool audio_output_default=true;
    AudioOutputLabel audio_output_label;
    // Active game aspect, independent of the next-boot request above. The
    // PC child composes wide columns and keeps the affine for glyph shape.
    bool widescreen = false;
    // Outcomes retain their identity across the host/EE boundary. Only opaque
    // diagnostics carry text; native display bounds those to 30 glyphs.
    ::at1::settings::StatusMessage note;
    int preview_seconds=-1;
    bool operator==(const HostView &) const = default;
};
}


namespace at1::pc_settings {
inline constexpr unsigned row_count=7;
}
