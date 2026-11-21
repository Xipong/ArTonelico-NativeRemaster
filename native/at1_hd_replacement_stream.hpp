#pragma once

// CPU-only input to the existing XXH3 implementation, not a GS renderer or a
// replacement cache. Contract: GSTextureCache.cpp HashTextureLevel/Create and
// SourceRegion::Create in the pinned GS source (docs/rendering/scene/native-renderer-route.md).
// The caller binds read_index/read_block to one coherent logical VRAM snapshot,
// with this texture's TBP0/TBW/PSM. Never use upload packets, decoded RGBA, or the
// stale software memory() when the GPU is primary. No GPU readback is done here.
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace ps2::gs::gpu::replacement {

enum class Result { ok, unsupported_psm, invalid_dimensions, invalid_region, invalid_palette };

struct Region {
    // A zero extent means the full TEX0 axis, not an empty image. Origin is
    // meaningful only for a nonzero extent. Derive it from CURRENT CLAMP, never
    // from the old -r<hex64> filename's historical origin.
    std::uint32_t x = 0, y = 0, width = 0, height = 0;
};

inline Region source_region(std::uint64_t tex0, std::uint64_t clamp) {
    Region r;
    const auto axis = [](std::uint32_t mode, std::uint32_t mn, std::uint32_t mx,
                         std::uint32_t size, std::uint32_t &origin, std::uint32_t &extent) {
        if (mode == 2 && mx >= mn) {
            const std::uint32_t n = mx - mn + 1;
            if (n < size || mx >= size) origin = mn, extent = n;
        } else if (mode == 3 && mn != 0) {
            const std::uint32_t n = ((mn | mx) - mx) + 1;
            if (n < size || (mx != 0 && n <= size)) origin = mx, extent = n;
        }
    };
    axis(static_cast<std::uint32_t>(clamp & 3), static_cast<std::uint32_t>((clamp >> 4) & 1023),
         static_cast<std::uint32_t>((clamp >> 14) & 1023), 1u << ((tex0 >> 26) & 15), r.x, r.width);
    axis(static_cast<std::uint32_t>((clamp >> 2) & 3), static_cast<std::uint32_t>((clamp >> 24) & 1023),
         static_cast<std::uint32_t>((clamp >> 34) & 1023), 1u << ((tex0 >> 30) & 15), r.y, r.height);
    return r;
}

inline std::uint32_t palette_entries(std::uint32_t psm) {
    switch (psm) {
    case 0x13: case 0x1b: return 256;
    case 0x14: case 0x24: case 0x2c: return 16;
    default: return 0;
    }
}

// Append ONE level to an already reset streaming XXH3-64 state. Append further
// applicable game mip levels to the SAME state before digesting; a pack without
// DDS mips does not imply that the game hash has no mip levels. The caller must
// supply per-level TBP/TBW and region.AdjustForMipmap equivalents if needed.
//
// read_index(x,y) -> native GS index (not palette-expanded RGBA).
// read_block(x,y) -> span<const uint8_t,256> for the raw GS block containing (x,y).
// update(span<const uint8_t>) must consume its input synchronously, e.g. call
// XXH3_64bits_update; row/palette scratch storage is reused immediately.
// Unsupported inputs are rejected BEFORE any callback is invoked.
// Covers the five indexed formats actually present in the user's BC3 pack.
// Direct colour/depth and TEX0 exponents above the native GS limit are refused.
template <class ReadIndex, class ReadBlock, class Update>
Result stream_indexed_level(std::uint32_t psm, std::uint32_t tw, std::uint32_t th,
                            Region region, ReadIndex read_index, ReadBlock read_block, Update update) {
    if (!palette_entries(psm)) return Result::unsupported_psm;
    if (tw > 10 || th > 10) return Result::invalid_dimensions;
    if ((!region.width && region.x) || (!region.height && region.y) ||
        region.x > 1023 || region.y > 1023 || region.width > 1024 || region.height > 1024 ||
        (region.width && region.x + region.width > 1024) ||
        (region.height && region.y + region.height > 1024)) return Result::invalid_region;
    const std::uint32_t width = region.width ? region.width : 1u << tw;
    const std::uint32_t height = region.height ? region.height : 1u << th;
    const bool masked = psm == 0x1b || psm == 0x24 || psm == 0x2c;
    const std::uint32_t block_width = psm == 0x13 ? 16 : psm == 0x14 ? 32 : 8;
    const std::uint32_t block_height = masked ? 8 : 16;
    // Match the source predicate, including its asymmetry: a Y-only region
    // starting at zero can still take the raw-block path. X regions cannot.
    const bool expand = width < block_width || height < block_height || masked || region.width || region.y;
    if (expand) {
        std::array<std::uint8_t, 1024> row;
        for (std::uint32_t y = 0; y < height; ++y) {
            for (std::uint32_t x = 0; x < width; ++x)
                row[x] = static_cast<std::uint8_t>(read_index(region.x + x, region.y + y));
            update(std::span<const std::uint8_t>(row.data(), width));
        }
    } else {
        // GS block order is coordinate order, NOT ascending VRAM address.
        // PSMT4's normal-size branch hashes packed raw blocks, not one byte per
        // index; its small/region branch above deliberately does the opposite.
        for (std::uint32_t y = 0; y < height; y += block_height)
            for (std::uint32_t x = 0; x < width; x += block_width)
                update(std::span<const std::uint8_t, 256>(read_block(x, y)));
    }
    return Result::ok;
}

// PSMCT32 is also produced by the original TIM/indexed -> RGBA leaf. Full
// blocks hash raw GS bytes, not linear upload/RGBA order. Small/region textures
// use rtx32's little-endian output, with the pinned HashTextureLevel byte offset
// (rect.left - block_rect.left), deliberately NOT multiplied by four. Retain
// that upstream key contract even for a non-block-aligned current X region.
// CT24/16/depth are not CT32 aliases: their rtx/TEXA contracts remain unsupported.
template <class ReadPixel, class ReadBlock, class Update>
Result stream_color32_level(std::uint32_t tw, std::uint32_t th, Region region,
                            ReadPixel read_pixel, ReadBlock read_block, Update update) {
    if (tw > 10 || th > 10) return Result::invalid_dimensions;
    if ((!region.width && region.x) || (!region.height && region.y) ||
        region.x > 1023 || region.y > 1023 || region.width > 1024 || region.height > 1024 ||
        (region.width && region.x + region.width > 1024) ||
        (region.height && region.y + region.height > 1024)) return Result::invalid_region;
    const auto width = region.width ? region.width : 1u << tw;
    const auto height = region.height ? region.height : 1u << th;
    if (width < 8 || height < 8 || region.width || region.y) {
        std::array<std::uint8_t, 4096> row;
        const auto left = region.x & ~7u, byte_offset = region.x - left;
        for (std::uint32_t y = 0; y < height; ++y) {
            std::uint32_t previous = ~0u, value = 0;
            for (std::uint32_t i = 0; i < width * 4; ++i) {
                const auto at = byte_offset + i, x = left + at / 4;
                if (x != previous) value = read_pixel(x, region.y + y), previous = x;
                row[i] = static_cast<std::uint8_t>(value >> ((at & 3u) * 8));
            }
            update(std::span<const std::uint8_t>(row.data(), width * 4));
        }
    } else {
        for (std::uint32_t y = 0; y < height; y += 8)
            for (std::uint32_t x = 0; x < width; x += 8)
                update(std::span<const std::uint8_t, 256>(read_block(x, y)));
    }
    return Result::ok;
}

// The palette MUST already be the active 16/256 entries in index order, expanded
// to 32-bit GS RGBA with CPSM/CSA/CSM/TEXA applied, for this setup's CLUT SLOT.
// Raw CBP memory, the latest global CLUT, and an arbitrary 512-entry slot are not
// substitutes. This serializes little-endian explicitly, including raw alpha.
template <class Update>
Result stream_palette(std::uint32_t psm, std::span<const std::uint32_t> expanded, Update update) {
    const std::uint32_t entries = palette_entries(psm);
    if (!entries) return Result::unsupported_psm;
    if (expanded.size() != entries) return Result::invalid_palette;
    std::array<std::uint8_t, 1024> bytes;
    for (std::size_t i = 0; i < expanded.size(); ++i)
        for (unsigned byte = 0; byte < 4; ++byte)
            bytes[i * 4 + byte] = static_cast<std::uint8_t>(expanded[i] >> (byte * 8));
    update(std::span<const std::uint8_t>(bytes.data(), entries * 4));
    return Result::ok;
}

} // namespace ps2::gs::gpu::replacement
