// Project-owned format adapter, not a renderer or a VRAM->PCSX2 hash function.
// Contract evidence: docs/content/textures/hd-textures.md, PCSX2 TextureName/HashCacheKey::Create.
#pragma once
#include <cstdint>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <string>

namespace artonelico::hd {
struct ReplacementKey {
    std::uint64_t tex0_hash = 0, clut_hash = 0;
    std::uint32_t region_width = 0, region_height = 0, bits = 0;

    static constexpr bool has_palette(std::uint32_t psm) {
        return psm == 0x13 || psm == 0x14 || psm == 0x1b || psm == 0x24 || psm == 0x2c;
    }

    // Digests MUST already be PCSX2-compatible: XXH3 over the exact texture-level
    // byte stream and expanded 32-bit CLUT entries, not native cache identities,
    // PNG/DDS bytes, upload packet bytes or linear RGBA pixels indiscriminately.
    static ReplacementKey from_compatible_hashes(
        std::uint64_t texture_digest, std::uint64_t palette_digest,
        std::uint64_t tex0, std::uint64_t texa,
        std::uint32_t region_w = 0, std::uint32_t region_h = 0) {
        const auto psm = static_cast<std::uint32_t>((tex0 >> 20) & 63);
        const bool palette = has_palette(psm);
        const bool expand_alpha = psm == 1 || psm == 2 || psm == 0x0a ||
                                  psm == 0x31 || psm == 0x32 || psm == 0x3a;
        if (!palette && !expand_alpha && psm != 0 && psm != 0x30)
            throw std::invalid_argument("unsupported GS PSM");
        if (region_w > 65535 || region_h > 65535)
            throw std::invalid_argument("source region exceeds uint16 contract");
        ReplacementKey key;
        key.tex0_hash = texture_digest;
        key.clut_hash = palette ? palette_digest : 0;
        key.region_width = region_w;
        key.region_height = region_h;
        key.bits = psm | (static_cast<std::uint32_t>((tex0 >> 26) & 15) << 6) |
                         (static_cast<std::uint32_t>((tex0 >> 30) & 15) << 10);
        // Bit 14 was TCC; current PCSX2 deliberately clears it when loading old names.
        if (expand_alpha) {
            key.bits |= static_cast<std::uint32_t>(texa & 255) << 15;
            key.bits |= static_cast<std::uint32_t>((texa >> 15) & 1) << 23;
            key.bits |= static_cast<std::uint32_t>((texa >> 32) & 255) << 24;
        }
        return key;
    }

    // Same extension-free normalized key as index_hd_pack.py entries[].key.lookup_name.
    // Old -r<hex64> pack filenames need NOT be renamed: the index maps them here.
    std::string lookup_name() const {
        std::ostringstream out;
        // A failed allocation must not publish a truncated key as a valid
        // cached identity. Let the caller retry the complete lookup.
        out.exceptions(std::ios::badbit | std::ios::failbit);
        out << std::hex << tex0_hash;
        if (has_palette(bits & 63)) out << '-' << clut_hash;
        if (region_width || region_height)
            out << "-r" << std::dec << region_width << 'x' << region_height;
        out << '-' << std::hex << std::setfill('0') << std::setw(8) << (bits & ~(1u << 14));
        return out.str();
    }
};
} // namespace artonelico::hd
