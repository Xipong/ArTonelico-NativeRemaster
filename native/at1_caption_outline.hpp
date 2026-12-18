#pragma once

#include "at1_sha256.hpp"
#include "stb_truetype.h"
#include <algorithm>
#include <cmath>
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

using Mask = std::vector<std::uint8_t>;

// Exact circular maximum on the dense alpha grid. Moving from the pole
// of the disk toward its centre only widens the horizontal chord. Each
// horizontal offset is merged once per input row, regardless of radius.
inline Mask dilate(const Mask &ink, int width, int height, int radius) {
    Mask result(ink.size());
    Mask chord(width);
    const auto merge = [](std::span<std::uint8_t> dst, std::span<const std::uint8_t> src) {
        for (std::size_t x = 0; x < src.size(); ++x)
            dst[x] = std::max(dst[x], src[x]);
    };
    const auto output = [&](int y) { return std::span(result).subspan(std::size_t(y) * width, width); };
    for (int y = 0; y < height; ++y) {
        const auto row = std::span(ink).subspan(std::size_t(y) * width, width);
        std::copy(row.begin(), row.end(), chord.begin());
        int dx = 0;
        for (int dy = radius; dy >= 0; --dy) {
            const int limit = radius * radius - dy * dy;
            while (dx + 1 < width && (dx + 1) * (dx + 1) <= limit) {
                ++dx;
                merge(std::span(chord).subspan(dx), row.first(width - dx));
                merge(std::span(chord).first(width - dx), row.subspan(dx));
            }
            if (y >= dy) merge(output(y - dy), chord);
            if (dy && y + dy < height) merge(output(y + dy), chord);
        }
    }
    return result;
}

struct Glyph {
    int x{}, y{}, advance{};
    unsigned width{}, height{};
    Mask alpha;
};

class Font {
public:
    // stb_truetype requires trusted bytes. Validate the entire pinned font
    // before inspecting its SFNT tables and keep those bytes alive while used.
    using Admit = bool (*)(const identity::Hash &);
    explicit Font(std::span<const std::uint8_t> bytes,
                  Admit admit = [](const identity::Hash &hash) { return hash == font_sha; }) {
        if (!admit(identity::sha256(bytes)))
            throw std::runtime_error("caption font identity");
        if (!stbtt_InitFont(&font_, bytes.data(), 0))
            throw std::runtime_error("caption font tables");
    }

    Glyph rasterize(unsigned codepoint, unsigned em) const {
        if (em < 8 || em > 32) throw std::runtime_error("caption glyph coverage");
        return rasterize_pixels(codepoint, em * 4);
    }

    Glyph rasterize_pixels(unsigned codepoint, unsigned em_pixels) const {
        const int index = stbtt_FindGlyphIndex(&font_, int(codepoint));
        if (!index || !em_pixels || em_pixels > 128) throw std::runtime_error("font glyph coverage");
        const float scale = stbtt_ScaleForMappingEmToPixels(&font_, float(em_pixels));
        int advance = 0;
        stbtt_GetGlyphHMetrics(&font_, index, &advance, nullptr);
        Glyph result;
        result.advance = int(std::lround(float(advance) * scale * 64));
        if (result.advance <= 0 || result.advance > 192 * 64)
            throw std::runtime_error("caption glyph advance");
        if (codepoint == 32 || codepoint == 0x3000) return result;

        int x0, y0, x1, y1;
        stbtt_GetGlyphBitmapBox(&font_, index, scale, scale, &x0, &y0, &x1, &y1);
        const int width = x1 - x0, height = y1 - y0;
        if (std::abs(x0) > 192 || std::abs(y0) > 192 || width < 1 || width > 192 || height < 1 || height > 192)
            throw std::runtime_error("caption glyph bounds");

        std::vector<std::uint8_t> coverage(std::size_t(width) * height);
        stbtt_MakeGlyphBitmap(&font_, coverage.data(), width, height, width, scale, scale, index);
        int left = width, top = height, right = 0, bottom = 0;
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                if (!coverage[std::size_t(y) * width + x]) continue;
                left = std::min(left, x); top = std::min(top, y);
                right = std::max(right, x + 1); bottom = std::max(bottom, y + 1);
            }
        }
        if (left >= right || top >= bottom) throw std::runtime_error("caption missing ink");
        result.x = x0 + left;
        result.y = y0 + top;
        result.width = unsigned(right - left);
        result.height = unsigned(bottom - top);
        result.alpha.reserve(std::size_t(result.width) * result.height);
        for (int y = top; y < bottom; ++y) {
            const auto row = coverage.begin() + std::size_t(y) * width;
            result.alpha.insert(result.alpha.end(), row + left, row + right);
        }
        return result;
    }

private:
    stbtt_fontinfo font_{};
};
}
