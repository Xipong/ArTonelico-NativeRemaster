// No SDL window: the public System PC glyph path plus real private GDI rasterization.
#include "at1_font_profiles.hpp"
#include "at1_font_raster.hpp"
#include "at1_system_menu.hpp"
#include "at1_native_ui.hpp"
#include <iostream>
#include <string_view>

bool caption(char32_t, at1::native_ui::Glyph &g) { g.advance = 23; return true; }

int main(int argc, char **argv) {
    if (argc != 2) return 10;
    const std::string_view mode = argv[1];
    at1::native_ui::Glyph actual;
    constexpr auto scalar = U'А';
    if (mode == "caption") {
        at1::native_ui::pc_caption_rasterizer.store(caption);
        return ps2::at1_system_menu::rasterize_pc_glyph(scalar, actual) && actual.advance == 23 ? 0 : 11;
    }
    const auto root = std::filesystem::path(argv[0]).parent_path();
    try {
        ps2::at1_system_menu::prepare_pc_font(root);
    } catch (const std::exception &error) {
        if (mode == "refuse") return 0;
        std::cerr << error.what() << '\n'; return 16;
    }
    const bool ready = ps2::at1_system_menu::rasterize_pc_glyph(scalar, actual);
    if (mode == "refuse") return ready ? 12 : 0;
    using namespace ps2::at1_text;
    NativeFontConfig expected{root / "assets/fonts/mplusrounded1c/MPLUSRounded1c-Medium.ttf",
        "Rounded Mplus 1c Medium", 500, mode == "edited" ? 18 : 20, mode == "edited" ? 18 : 19};
    if (mode == "serif") {
        expected = {root / "assets/fonts/ptserifcaption/PT_Serif-Caption-Web-Regular.ttf",
            "PT Serif Caption", 400, 22, 20};
    }
    expected.proportional = true;
    Tile tile{};
    NativeGlyphMetrics metrics{};
    std::string error;
    if (!font_backend::rasterize(scalar, expected, tile, error, &metrics, 1)) {
        std::cerr << error << '\n'; return 13;
    }
    if (mode == "serif") return 0; // verify alternate bundled bytes and metrics with real GDI
    if (!ready || actual.alpha4 != tile || actual.advance != metrics.advance) return 14;
    if (mode == "edited") {
        expected.em = 20; expected.baseline = 19;
        if (!font_backend::rasterize(scalar, expected, tile, error, nullptr, 1) || actual.alpha4 == tile)
            return 15; // ensure the edited acceptance discriminates against the old defaults
    }
    return 0;
}
