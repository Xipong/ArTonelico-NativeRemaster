#pragma once
#include "native_raster_shape.hpp"

#include <bit>
#include <cstdint>

namespace ps2::renderer::gpu::hw::scene_bank_copy {

// Both color owners are explicit native resources. This predicate proves
// the half-texel-centered copy lane;
// the result can read the corresponding physical sample of the *same* chart.
struct Chart {
    std::uint32_t logical_w{}, logical_h{}, raster_w{}, raster_h{};
    bool widescreen{};
    float x_scale = widescreen ? 0.75f : 1.0f;
    bool operator==(const Chart &) const = default;
};
struct Source {
    std::uint32_t psm{};
    Chart chart{};
    bool color_owned{};
    bool write_disjoint{}; // actual RGB/Z writers, including a frozen batch
    std::uint64_t resource{}; // explicit native color identity
};
struct Plan {
    bool admit{};
    bool reads_old_color{};
};

inline Plan plan(const ScenePrimitive &r, const std::uint32_t *s, Chart target,
                 const Source &source, bool existing_color, bool mip_selection,
                 bool replacement, std::uint32_t native_rendered_tag = 0,
                 bool exact_material = false,std::uint64_t target_resource = 0) noexcept {
    using U = std::uint32_t;
    constexpr U textured = 2u, fog = 4u, alpha_blend = 8u, fst = 16u;
    constexpr U conflicting = fog | 64u | 128u | 1024u | 4096u; // fog, TEST alpha/DATE, PABE, FBA
    constexpr U tcc = 8192u, aem = 32768u;
    const U flags = s[0], modes = s[7];
    if (mip_selection || replacement || (r.kind()!=ScenePrimitive::Kind::rectangle || (r.provenance&~native_rendered_tag)) ||
        !(source.chart == target) || !source.color_owned || !source.write_disjoint ||
        !target.logical_w || !target.logical_h || !target.raster_w || !target.raster_h ||
        target.logical_w > 1023 || target.logical_h > 1023 ||
        (flags & (textured | fst)) != (textured | fst) ||
        (!exact_material && ((flags & conflicting) || (modes >> 28) ||
         ((modes >> 20) & 3u) != 0u || (s[4] & 0x00ffffffu))) ||
        s[24] != ~0u ||
        s[3] != 1 || s[14] != 1 || source.psm != 1) return {};
    if(!source.resource || !target_resource || source.resource==target_resource)return {};
    const U w = target.logical_w, h = target.logical_h;
    if (r.bounds!=std::array<std::uint16_t,4>{0,0,std::uint16_t(w-1),std::uint16_t(h-1)} ||
        r.rectangle().origin[0] != 0 || r.rectangle().origin[1] != 0 || r.rectangle().extent[0] != float(w) || r.rectangle().extent[1] != float(h) ||
        (s[10] & 65535u) || (s[11] & 65535u) || (s[10] >> 16) < w - 1 || (s[11] >> 16) < h - 1 ||
        r.stq[0][0] != 8.0f || r.stq[0][1] != 8.0f || r.stq[1][0] != float(w*16u+8u) || r.stq[1][1] != float(h*16u+8u)) return {};
    // At canonical scale, UV=(integer cell+0.5) addresses that cell under
    // point or bilinear filtering (one nonzero tap). No effective tap wraps.
    for (unsigned axis=0; axis!=2; ++axis) {
        const U lg=(s[15]>>(8*axis))&255u, length=axis?h:w;
        const U mode=(modes>>(24+2*axis))&3u;
        if (lg>10 || (1u<<lg)<length || mode>1) return {};
    }
    // With separate native source and destination bindings, material state
    // does not change the named source owner. Require a fully initialized
    // destination for any newly admitted material, including masked writes.
    if (exact_material) return {existing_color, true};
    bool reads_old_color = false;
    if (flags & alpha_blend) {
        if (!(flags & 2048u) || ((modes >> 12) & 255u) != 0x44u) return {}; // saturated GS source-over
        const U vertex_a=r.rgba[1]>>24;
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

} // namespace ps2::renderer::gpu::hw::scene_bank_copy
