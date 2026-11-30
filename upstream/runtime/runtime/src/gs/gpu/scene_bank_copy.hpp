#pragma once

#include <bit>
#include <cstdint>

namespace ps2::gs::gpu::hw::scene_bank_copy {

// COLOR provenance is supplied by the ordered scene owner, not the GS address
// alone. This predicate proves exactly the half-texel-centered 1x copy lane;
// the result can read the corresponding physical sample of the *same* chart.
struct Chart {
    std::uint32_t logical_w{}, logical_h{}, raster_w{}, raster_h{};
    bool widescreen{};
    float x_scale = widescreen ? 0.75f : 1.0f;
    bool operator==(const Chart &) const = default;
};
struct Source {
    std::uint32_t bp{}, bw{}, psm{};
    Chart chart{};
    bool color_owned{};
    bool write_disjoint{}; // actual RGB/Z writers, including a frozen batch
    std::uint64_t resource{}; // explicit native color identity, zero for an address consumer
};
struct Plan {
    bool admit{};
    bool reads_old_color{};
};

inline Plan plan(const std::uint32_t *r, const std::uint32_t *s, Chart target,
                 const Source &source, bool existing_color, bool mip_selection,
                 bool replacement, unsigned compatibility_scale, std::uint32_t native_rendered_tag = 0,
                 bool exact_material = false,std::uint64_t target_resource = 0) noexcept {
    using U = std::uint32_t;
    const auto f = [](U bits) { return std::bit_cast<float>(bits); };
    constexpr U textured = 2u, fog = 4u, alpha_blend = 8u, fst = 16u;
    constexpr U conflicting = fog | 64u | 128u | 1024u | 4096u; // fog, TEST alpha/DATE, PABE, FBA
    constexpr U tcc = 8192u, aem = 32768u;
    const U flags = s[0], modes = s[7];
    if (compatibility_scale != 1 || mip_selection || replacement || (r[1] & ~native_rendered_tag) != 1 ||
        !(source.chart == target) || !source.color_owned || !source.write_disjoint ||
        !target.logical_w || !target.logical_h || !target.raster_w || !target.raster_h ||
        target.logical_w > 1023 || target.logical_h > 1023 ||
        (flags & (textured | fst)) != (textured | fst) ||
        (!exact_material && ((flags & conflicting) || (modes >> 28) ||
         ((modes >> 20) & 3u) != 0u || (s[4] & 0x00ffffffu))) ||
        s[24] != ~0u ||
        s[3] != 1 || s[14] != 1 || source.psm != 1) return {};
    if(source.resource && target_resource) {
        if(source.resource==target_resource)return {};
    } else if(source.bp != s[12] || source.bw != s[13] || source.bp == s[1] ||
        (source.bp & 31u) || (s[1] & 31u) || s[2] != source.bw ||
        source.bw * 64u != target.logical_w) return {};
    const U w = target.logical_w, h = target.logical_h;
    if (r[2] || r[3] != ((h - 1) << 16 | (w - 1)) ||
        f(r[4]) != 0 || f(r[5]) != 0 || f(r[6]) != float(w) || f(r[7]) != float(h) ||
        (s[10] & 65535u) || (s[11] & 65535u) || (s[10] >> 16) < w - 1 || (s[11] >> 16) < h - 1 ||
        f(r[15]) != 8.0f || f(r[16]) != 8.0f || f(r[18]) != float(w*16u+8u) || f(r[19]) != float(h*16u+8u)) return {};
    // At canonical scale, UV=(integer cell+0.5) addresses that cell under
    // point or bilinear filtering (one nonzero tap). No effective tap wraps.
    for (unsigned axis=0; axis!=2; ++axis) {
        const U lg=(s[15]>>(8*axis))&255u, length=axis?h:w;
        const U mode=(modes>>(24+2*axis))&3u;
        if (lg>10 || (1u<<lg)<length || mode>1) return {};
    }
    // With separate native source and destination bindings, material state
    // does not change the source address proof. Require a fully initialized
    // destination for any newly admitted material, including masked writes.
    if (exact_material) return {existing_color, true};
    bool reads_old_color = false;
    if (flags & alpha_blend) {
        if (!(flags & 2048u) || ((modes >> 12) & 255u) != 0x44u) return {}; // saturated GS source-over
        const U vertex_a=r[13]>>24;
        const U alpha=(flags&tcc) ? (vertex_a*(s[20]&255u))>>7 : vertex_a;
        // Exact endpoints only. With CT24 AEM, black RGB can still have
        // alpha zero and must keep the destination rather than copy black.
        if (alpha!=128u) return {};
        reads_old_color = (flags & (tcc|aem)) == (tcc|aem);
    }
    // A depth test can prevent RGB overwrite irrespective of the texture.
    if ((flags&512u) && ((modes>>8)&3u)!=1u) reads_old_color=true;
    if (reads_old_color && !existing_color) return {};
    return {true,reads_old_color};
}

} // namespace ps2::gs::gpu::hw::scene_bank_copy
