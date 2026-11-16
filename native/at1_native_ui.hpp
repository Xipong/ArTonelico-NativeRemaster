#pragma once
// Native PC-page assets and geometry. No guest addresses or GS register words
// cross this contract. The renderer may refuse BEFORE committing any work.
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace at1::native_ui {
struct Glyph {
    std::array<std::uint8_t, 24 * 12> alpha4{}; // low nibble = left pixel
    int advance = 0;
};
using Raster = bool (*)(char32_t, Glyph &);
struct Quad { int x{}, y{}, size = 14; Glyph glyph; };
struct Canvas {
    int x{}, y{};
    unsigned width{}, height{};
    // Straight RGB; alpha uses the explicit 0..128 UI opacity domain.
    // Row-major dense pixels: (width*raster_scale) x (height*raster_scale).
    std::vector<std::uint32_t> rgba;
    // Geometry remains logical source pixels. Append to preserve old aggregates.
    unsigned raster_scale = 1;
};
using Submit = bool (*)(const Canvas &);
// Configure only at renderer startup, before EE execution. Tests can install
// controlled font/render boundaries without substituting the layout consumer.
inline std::atomic<Submit> submitter{nullptr};
inline std::atomic<Raster> rasterizer{nullptr};
inline void install(Submit submit, Raster raster) {
    rasterizer.store(raster, std::memory_order_release);
    submitter.store(submit, std::memory_order_release);
}
inline bool available() { return submitter.load() && rasterizer.load(); }
inline bool valid(const Canvas &c) {
    return (c.raster_scale == 1 || c.raster_scale == 2 || c.raster_scale == 4) &&
        c.width && c.width <= 432 && c.height && c.height <= 268 &&
        c.x >= 0 && c.y >= 0 && c.x <= 2048 - int(c.width) && c.y <= 2048 - int(c.height) &&
        c.rgba.size() == std::size_t(c.width) * c.height * c.raster_scale * c.raster_scale;
}
// Native draw stream: each fixed-size record owns a logical pixel index followed
// by all density*density source texels for that pixel, in local row-major order.
// Entirely transparent logical pixels need no record: source-over preserves all
// destination bytes there, even when the source has nonzero hidden RGB.
struct PixelStream {
    std::vector<std::uint32_t> words;
    std::uint32_t count = 0;
};
// Use the stream only when it is strictly smaller than the dense canvas. False
// preserves out and selects the ordinary dense path; allocation failure also
// leaves out untouched and is handled before renderer publication by the caller.
inline bool make_pixel_stream(const Canvas &c, PixelStream &out) {
    if (!valid(c)) return false;
    const auto density = c.raster_scale, stride = c.width * density;
    const auto record_words = 1u + density * density;
    // Bounded scratch occupancy avoids a second scan of the dense RGBA image.
    // At maximum canvas extent this is 14,472 stack bytes, independent of
    // raster density; the second pass touches only retained source blocks.
    std::array<std::uint64_t, (432 * 268 + 63) / 64> occupied{};
    std::uint32_t count = 0;
    for (unsigned y = 0; y < c.height; ++y) for (unsigned x = 0; x < c.width; ++x) {
        bool visible = false;
        for (unsigned sy = 0; sy < density; ++sy) for (unsigned sx = 0; sx < density; ++sx) {
            const auto alpha = c.rgba[(y * density + sy) * stride + x * density + sx] >> 24;
            if (alpha > 128) return false;
            visible |= alpha != 0;
        }
        if (visible) {
            const auto pixel = y * c.width + x;
            occupied[pixel / 64] |= std::uint64_t{1} << (pixel % 64);
            ++count;
        }
    }
    if (std::size_t(count) * record_words >= c.rgba.size()) return false;
    PixelStream next;
    next.count = count;
    next.words.reserve(std::size_t(count) * record_words);
    for (unsigned bucket = 0; bucket < (c.width * c.height + 63) / 64; ++bucket) {
        auto bits = occupied[bucket];
        while (bits) {
            const auto pixel = bucket * 64 + std::countr_zero(bits);
            bits &= bits - 1;
            const auto x = pixel % c.width, y = pixel / c.width;
            next.words.push_back(pixel);
            for (unsigned sy = 0; sy < density; ++sy) {
                const auto first = c.rgba.begin() + (y * density + sy) * stride + x * density;
                next.words.insert(next.words.end(), first, first + density);
            }
        }
    }
    out = std::move(next);
    return true;
}
// All glyphs/metrics and bounds are checked before publication. Never silently
// clip a missing glyph or overflowing label into a successful native page.
inline bool line(std::u32string_view text, int x, int y, Raster raster, std::vector<Quad> &out) {
    if (!raster || text.size() > 60 || x < 0 || x > 432 || y < 0 || y > 268 - 14) return false;
    std::vector<Quad> next;
    for (auto scalar : text) {
        Glyph glyph;
        if (!raster(scalar, glyph) || glyph.advance <= 0 || glyph.advance > 24 || x > 432 - 14) return false;
        next.push_back({x, y, 14, glyph});
        x += std::max(1, (glyph.advance * 14 + 12) / 24);
    }
    out.insert(out.end(), next.begin(), next.end());
    return true;
}
inline bool paint(std::span<const Quad> quads, unsigned opacity, Canvas &out) {
    if (!valid(out) || opacity > 128 || quads.size() > 540) return false;
    for (const auto &q : quads)
        if (q.size != 14 || q.x < 0 || q.y < 0 || q.x > int(out.width) - q.size || q.y > int(out.height) - q.size) return false;
    std::fill(out.rgba.begin(), out.rgba.end(), 0);
    // Legacy alpha4 glyphs can fill a dense target, but cannot invent detail
    // beyond their 24px source. Outline/caption producers supply dense RGBA.
    const int scale = int(out.raster_scale);
    for (const auto &q : quads) for (int y = 0; y < q.size * scale; ++y) for (int x = 0; x < q.size * scale; ++x) {
        const auto sx = x * 24 / (q.size * scale), sy = y * 24 / (q.size * scale);
        const auto a = ((q.glyph.alpha4[sy * 12 + sx / 2] >> ((sx & 1) * 4)) & 15) * opacity / 15;
        auto &pixel = out.rgba[(q.y * scale + y) * (out.width * scale) + q.x * scale + x];
        // The page uses one white ink. Union coverage prevents a later tile's
        // transparent bearing from erasing an earlier proportional glyph.
        if (a > (pixel >> 24)) pixel = 0x00ffffffu | (a << 24);
    }
    return true;
}
// CPU oracle for the compatibility framebuffer bridge's signed /128 rule.
inline std::uint32_t blend(std::uint32_t source, std::uint32_t destination) {
    const int a = int(source >> 24);
    if (!a) return destination;
    std::uint32_t out = source & 0xff000000u;
    for (unsigned shift = 0; shift < 24; shift += 8) {
        const int s = int(source >> shift & 255), d = int(destination >> shift & 255);
        const int delta = (s - d) * a;
        const int floor = delta >= 0 ? delta / 128 : -((-delta + 127) / 128);
        out |= std::uint32_t(std::clamp(d + floor, 0, 255)) << shift;
    }
    return out;
}
}
