#include "at1_font_raster.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

using namespace ps2::at1_text;

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    NativeFontConfig config;
    config.file = std::filesystem::absolute(argv[1]);
    config.em = 20;
    config.baseline = 19;
    config.proportional = true;
    Tile tile{};
    std::string error;
    NativeGlyphMetrics metric{};
    const auto raster = [&](char32_t c, const NativeFontConfig &font, int inset) {
        return font_backend::rasterize(c, font, tile, error, &metric, inset);
    };
    const auto blank = [&] { return std::all_of(tile.begin(), tile.end(), [](auto n) { return !n; }); };
    const std::u32string punctuation = U"…№«»";
    const auto check = [&](char32_t scalar, const NativeFontConfig &font, int inset) {
        if (raster(scalar, font, inset) && blank() == (scalar == U' ') &&
            metric.advance > 0 && metric.advance <= 24 && metric.ink_right >= 0 && metric.ink_right <= 24)
            return true;
        std::cerr << "invalid guest tile " << unsigned(scalar) << ": " << error << '\n';
        return false;
    };
    for (bool proportional : {false, true}) {
        config.proportional = proportional;
        font_backend::ColdRasterScope scope;
        for (char32_t c = U' '; c <= U'~'; ++c)
            if (!check(c, config, proportional ? 1 : 0)) return 3;
        for (char32_t c : std::u32string(U"Ёё"))
            if (!check(c, config, 0) || !check(c, config, 1)) return 4;
        for (char32_t c = U'А'; c <= U'я'; ++c)
            if (!check(c, config, 0) || !check(c, config, 1)) return 5;
        for (char32_t c : punctuation)
            if (!check(c, config, proportional ? 1 : 0)) return 6;
        if (!raster(U'А', config, 0)) return 7;
        const auto first = tile;
        if (!raster(U'Б', config, 0) || tile == first) return 8;
        if (!raster(U'А', config, 0) || tile != first) return 9;
        auto foreign = config;
        ++foreign.em;
        if (raster(U'А', foreign, 0) || raster(U'漢', config, 0) ||
            raster(U'А', config, 2) || !scope.finish(error)) return 10;
    }
    const auto real_font = config.file;
    config.file = real_font.parent_path() / "scratch-face.ttf";
    std::ofstream(config.file) << "not a font";
    if (raster(U'А', config, 0)) return 11;
    std::filesystem::copy_file(real_font, config.file, std::filesystem::copy_options::overwrite_existing);
    {
        font_backend::ColdRasterScope scope;
        if (!raster(U'А', config, 0)) return 12;
        std::ofstream(config.file, std::ios::trunc) << "replaced during preparation";
        if (scope.finish(error) || error.empty()) return 13;
    }
    config.file = real_font;
    return raster(U'А', config, 0) ? 0 : 14;
}
