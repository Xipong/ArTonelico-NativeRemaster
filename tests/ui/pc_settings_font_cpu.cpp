// Verify the font a window receives from a delivered, executable-relative asset tree.
#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"
#include "at1_system_menu.hpp"
#include "ui/text/labels.hpp"

#include <algorithm>
#include <cassert>
#include <iostream>
#include <set>

// External edits are not part of this installed-bundled-font fixture.
namespace ps2::at1_ui_text::detail { void load_label_edits() {} }

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    const std::string_view mode = argv[2];
    namespace page = ps2::at1_system_menu;
    namespace label = ps2::at1_ui_text;
    namespace ui = at1::native_ui;
    label::prepare_label_font();
    assert(label::label_font_ready() == (mode == "accept"));
    try {
        page::prepare_pc_font(argv[1]);
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return mode == "reject" ? 0 : 1;
    }
    if (mode == "reject") return 1;
    std::set<std::array<std::uint8_t,288>> letters;
    for (char32_t c = 32; c <= U'ё'; ++c) {
        const bool cyrillic = c == U'Ё' || c == U'ё' || (c >= U'А' && c <= U'я');
        const auto *glyph = page::bundled_pc_glyph(c);
        if (c > 126 && !cyrillic) { assert(!glyph); continue; }
        assert(glyph && glyph->advance > 0 && glyph->advance <= 24);
        assert(glyph->high);
        const auto bounds = ui::high_ink_bounds(*glyph->high);
        assert((bounds.x0 < bounds.x1) == (c != U' '));
        const bool ink = std::any_of(glyph->alpha4.begin(), glyph->alpha4.end(), [](auto b){ return b != 0; });
        assert(ink == (c != U' '));
        if (cyrillic) letters.insert(glyph->alpha4);
        at1::native_ui::Glyph drawn;
        assert(page::rasterize_pc_glyph(c, drawn));
        assert(drawn.alpha4 == glyph->alpha4 && drawn.advance == glyph->advance && drawn.high == glyph->high);
    }
    assert(letters.size() == 66);
    ui::Canvas canvas{0,0,400,40,{},4};
    canvas.glyph_mode=true;
    assert(at1::text_renderer::line(U"Экран: 2560 x 1440",0,0,page::rasterize_pc_glyph,canvas.glyphs));
    std::vector<std::uint32_t> stream;
    bool direct=false;
    assert(ui::valid(canvas) && ui::high_glyphs(canvas) && ui::make_glyph_stream(canvas,stream,direct));
    // The fallback now transports real 96px outlines even without menu.at1labels.
    assert(stream.at(4)==96);
    // This text comes from the original System screen, not PC settings.
    ui::LabelLayout value;
    assert(at1::text_renderer::layout_label(U"一文字ずつ",ui::LabelRole::setting_value,
        320*16,80*16,{0,0,640,448},label::detail::bundled_label_glyph,value));
    for (const char32_t c : std::u32string_view(U"AЁ一皿　")) {
        ui::LabelGlyph glyph;
        assert(label::detail::bundled_label_glyph(c,glyph));
        assert(glyph.advance>0 && glyph.advance<=ui::label_font_units);
        assert((glyph.ink.x1>glyph.ink.x0) == (c!=U'　'));
    }
    ui::LabelGlyph unset;
    assert(!label::detail::bundled_label_glyph(U'\n',unset));
}
