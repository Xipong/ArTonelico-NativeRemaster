#pragma once
#include "at1_text_overlay.hpp"

namespace ps2::at1_text::font_backend {
// Cold/private, one exact configuration per calling thread. Explicit TTFs are
// pinned against Windows writes/deletion and revalidated by file identity and
// change metadata on every call; a changed file/configuration replaces the session.
// No tile cache: glyph identity, bearing, advance and 24px crop guards run per glyph.
// System-font compatibility calls (empty file) deliberately do not reuse a session.
bool rasterize(char32_t scalar, const NativeFontConfig &font, Tile &out,
               std::string &error, NativeGlyphMetrics *metrics, int pen_inset);

// One cold, synchronous publication of story/UI/name tiles. The exact
// registered face remains pinned and the selected pathname is checked again
// before publication. Ordinary runtime/tool calls retain per-call validation.
class ColdRasterScope {
public:
    ColdRasterScope();
    ~ColdRasterScope();
    ColdRasterScope(const ColdRasterScope &)=delete;
    bool finish(std::string &error);
private:
    bool active_=false;
};

// Menu labels use the bundled face; translated dialogue may have its own.
// Outlines and advances
// are measured directly at 4x the profile metrics, not enlarged from Tile.
using LabelTile = std::array<std::uint8_t, 96 * 48>;
// Bind a snapshot of the exact face before the EE starts emitting UI.
// Call both functions on the same owner thread. Rebinding (including failure)
// discards the previous session for that role; glyph queries never reopen the font path.
enum class LabelFont { menu, translated_dialogue };
bool prepare_label(const NativeFontConfig &font, std::string &error, LabelFont role = LabelFont::menu);
bool rasterize_label(char32_t scalar, LabelTile &out,
                     std::string &error, NativeGlyphMetrics &metrics, LabelFont role = LabelFont::menu);
}
