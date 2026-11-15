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
}
