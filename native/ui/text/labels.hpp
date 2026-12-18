#pragma once

// Private glyph providers and retained logical ink. The state definitions stay
// in state.cpp so construction and destruction keep the original owner order.
#include "internal.hpp"
#include "../../at1_native_ui.hpp"
#include "../../at1_text_renderer.hpp"

#include <algorithm>
#include <list>

namespace ps2::at1_ui_text::detail {
namespace ui = ::at1::native_ui;
namespace coordinates = ::at1::ui_coordinates::source;

extern thread_local ::at1::text_renderer::GlyphCache label_renderer, dialogue_renderer;
extern std::optional<at1_text::NativeFontConfig> translated_dialogue_font;
extern ui::LabelRaster label_font;
extern thread_local ui::LabelRaster dialogue_font_override;

// Edited labels are owned UTF-8 data, not alternate guest source pointers.
// The EE owner loads once at startup; all successful native draws stay on it.
// Exact stock type-16 value identities; the generated catalog and caller
// chain still have to authenticate the source before these edits apply.
struct SystemLabelKey { std::string_view key; std::uint32_t source; };
inline constexpr SystemLabelKey system_label_keys[]{
    {"system.instant",0xa369d0},
    {"system.character-by-character",0xa369e0},
    {"system.off",0xa79578},
    {"system.on",0xa79580},
};
struct LabelEdits {
    std::array<std::u32string,14> field;
    std::array<std::u32string,8> actor;
    std::array<std::u32string,11> speaker;
    std::array<std::u32string,std::size(system_label_keys)> system;
};
extern thread_local LabelEdits label_edits;

inline constexpr unsigned dialogue_caller=0x13e8c0, dialogue_loop=0x13e9c0;
inline constexpr unsigned dialogue_frame=2160, dialogue_mark=2100, dialogue_count=2104;
inline constexpr unsigned dialogue_signature=0xd1a1090e;
inline constexpr unsigned scaled_dialogue_signature=0xd1a1090f;
constexpr unsigned journal_stride(unsigned mark) {
    return mark==dialogue_signature ? 10 : mark==scaled_dialogue_signature ? 12 : 0;
}
inline constexpr unsigned journal_bytes=2096-64;
inline constexpr unsigned max_dialogue_glyphs=journal_bytes/journal_stride(dialogue_signature);

// This is immutable logical text ink, not a retained frame or a draw
// receipt. Stable internal faces may reuse only an exact AOT journal.
// Changing prefixes and opacity reuse individual glyph coverage tiles.
struct DialogueInk {
    struct Glyph {
        std::uint32_t rgba{};
        int x16{},y16{};
        char32_t scalar{};
        unsigned scale{100};
        bool operator==(const Glyph &) const = default;
    };
    struct Key {
        std::array<Glyph,max_dialogue_glyphs> glyphs;
        unsigned count{},cell_x{},cell_y{};
        ui::LabelRaster raster{};
        std::uint64_t font_generation{};
        std::span<const Glyph> used() const { return std::span(glyphs).first(count); }
        bool matches(const Key &other) const {
            return raster==other.raster && font_generation==other.font_generation && cell_x==other.cell_x && cell_y==other.cell_y &&
                   std::ranges::equal(used(),other.used());
        }
    };
    Key key;
    ui::Canvas canvas;
};
inline constexpr unsigned translated_dialogue_bound=4096;
struct DialogueSourceProof {
    std::array<std::uint8_t,translated_dialogue_bound> bytes{};
    std::size_t size{};
    unsigned mark{};
    ui::LabelRaster raster{};
    std::uint64_t font_generation{};
};
struct DialogueCache {
    std::shared_ptr<const DialogueInk> ink;
    std::array<DialogueSourceProof,copy_count> sources;
};
extern thread_local DialogueCache dialogue_cache;
extern thread_local std::uint64_t dialogue_ink_font_epoch;

// These labels already belong to the native UI consumer. Preserve the
// existing per-draw authentication/admission, but keep successful, identical
// instance geometry on the EE owner rather than repeating glyph layout.
// All coverage and outline composition belongs to the GPU. Space/clip remain logical: the renderer still
// projects and clips each submission against that frame's actual drawable.
// The bundled face is immutable until prepare_label_font() resets it;
// externally installed/mutable providers do not share cached coverage.
struct PreparedLabel {
    std::u32string text;
    ui::LabelRole role;
    int phase_x,phase_y,cell16;
    std::array<int,4> speaker_clip{};
    bool fit_speaker{};
    ui::Canvas local;
    std::uint64_t font_generation{};
    bool matches(std::u32string_view value,ui::LabelRole r,int x,int y,int cell,std::array<int,4> clip_key,bool fit) const {
        return role==r && phase_x==x && phase_y==y && cell16==cell && text==value &&
            speaker_clip==clip_key && fit_speaker==fit && font_generation==label_renderer.generation();
    }
};
extern thread_local std::list<PreparedLabel> prepared_labels;

ui::LabelRaster dialogue_raster(unsigned text);
void parse_label_edits(std::string_view input);
void load_label_edits();
const ui::Canvas *prepare_label(std::u32string_view text,ui::LabelRole role,int x,int y,
                                coordinates::Rect clip,std::uint32_t color,unsigned opacity,
                                ui::Canvas &scratch,int cell=0,bool *speaker_width_exceeded=nullptr,bool speaker_extended=false,bool fit_speaker=false);
bool bundled_label_glyph(char32_t ch,ui::LabelGlyph &out);
#ifdef _WIN32
bool selected_dialogue_glyph(char32_t ch,ui::LabelGlyph &out);
#endif

} // namespace ps2::at1_ui_text::detail

namespace ps2::at1_ui_text {
// Private AOT journal entry points shared by the label consumer.
bool begin_dialogue(Cpu &c,std::span<const MenuCodepoint> pairs);
bool dialogue_glyph(Cpu &c);
int finish_dialogue(Cpu &c,std::span<const MenuCodepoint> pairs);
} // namespace ps2::at1_ui_text
