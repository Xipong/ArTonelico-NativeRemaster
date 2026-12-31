#pragma once

#include "at1_sha256.hpp"
#include "stb_truetype.h"
#include "ps2/font_raster.hpp"
#include <cstdint>
#include <span>
#ifdef AT1_PC_FONT_SHA256
#include <filesystem>
#include <fstream>
#include <string_view>
#endif
#include <stdexcept>
#include <vector>

namespace at1::caption_outline {
inline constexpr identity::Hash font_sha{
    0x7b,0x5a,0x0e,0x6d,0x88,0x69,0x6e,0x43,0xe9,0x5f,0x63,0x20,0x61,0x39,0x08,0xe5,
    0x3d,0x36,0xad,0x85,0x4b,0x4a,0x18,0xe4,0xa1,0xb8,0xd1,0xc1,0x9f,0xdb,0xf1,0xfe};
inline constexpr unsigned glyph_count = 161;

constexpr unsigned scalar(unsigned index) {
    if (index < 95) return index + 32;
    if (index == 95) return 0x401;
    if (index < 160) return 0x410 + index - 96;
    return 0x451;
}

#ifdef AT1_PC_FONT_SHA256
// The same build-pinned font inventory backs both native menu consumers.
inline bool bundled_face(const identity::Hash &hash) {
    constexpr std::string_view pins = "/" AT1_PC_FONT_SHA256 "/";
    return pins.find("/" + identity::hex(hash) + "/") != std::string_view::npos;
}

inline std::vector<std::uint8_t> read_bundled_face(const std::filesystem::path &path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    const auto size = file.tellg();
    if (size <= 0 || size > (16u << 20))
        throw std::runtime_error(path.string() + ": missing or oversized bundled TTF");
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    if (!file.seekg(0).read(reinterpret_cast<char *>(bytes.data()), size))
        throw std::runtime_error(path.string() + ": cannot read bundled TTF");
    return bytes;
}
#endif

using ps2::font::Mask;
using ps2::font::dilate;
using ps2::font::Glyph;

class Font {
    // The consumer provides stb_truetype; do not let it inspect untrusted SFNT
    // tables. The caller retains the pinned buffer for the lifetime of Font.
    struct StbFace {
        stbtt_fontinfo info{};
        int index(unsigned scalar) const { return stbtt_FindGlyphIndex(&info, int(scalar)); }
        float scale(unsigned em) const { return stbtt_ScaleForMappingEmToPixels(&info, float(em)); }
        int advance(int glyph) const {
            int units = 0;
            stbtt_GetGlyphHMetrics(&info, glyph, &units, nullptr);
            return units;
        }
        ps2::font::Box box(int glyph, float scale) const {
            ps2::font::Box b{};
            stbtt_GetGlyphBitmapBox(&info, glyph, scale, scale, &b.left, &b.top, &b.right, &b.bottom);
            return b;
        }
        void render(int glyph, float scale, int width, int height, std::span<std::uint8_t> dest) const {
            stbtt_MakeGlyphBitmap(&info, dest.data(), width, height, width, scale, scale, glyph);
        }
    };
    ps2::font::Font<StbFace> font_;

public:
    using Admit = bool (*)(const identity::Hash &);
    explicit Font(std::span<const std::uint8_t> bytes,
                  Admit admit = [](const identity::Hash &hash) { return hash == font_sha; })
        : font_([&] {
            if (!admit || !admit(identity::sha256(bytes)))
                throw std::runtime_error("caption font identity");
            StbFace face;
            if (!stbtt_InitFont(&face.info, bytes.data(), 0))
                throw std::runtime_error("caption font tables");
            return face;
        }(), 128, 192) {}

    Glyph rasterize(unsigned codepoint, unsigned em) const {
        if (em < 8 || em > 32) throw std::runtime_error("caption glyph coverage");
        return rasterize_pixels(codepoint, em * 4);
    }

    Glyph rasterize_pixels(unsigned codepoint, unsigned em_pixels) const {
        return font_.rasterize_pixels(codepoint, em_pixels, codepoint == 32 || codepoint == 0x3000);
    }
};
} // namespace at1::caption_outline
