#pragma once

// Noninteractive, short-lived quick-save/load notifications. The same
// localized text selector is used by window-owned error dialogs.
#include <cstdint>
#include "at1_native_ui.hpp"
#include <string_view>
#include <vector>

namespace quickmenu {

// The existing private native font supplies 24x24 nibble-alpha tiles; no GUI runtime.
using GlyphProvider = const at1::native_ui::Glyph *(*)(char32_t);
void use_font(GlyphProvider, bool russian);
std::string_view player_text(std::string_view english, std::string_view russian);

// The panel: straight (not premultiplied) RGBA, one std::uint32_t per pixel with red in the low byte, placed at x, y in window pixels.
struct Picture {
    std::vector<std::uint32_t> rgba;
    int width = 0, height = 0, x = 0, y = 0;
};

void draw_note(int window_width, int window_height, std::string_view text, Picture &out);

}  // namespace quickmenu
