#pragma once
// Frozen source-to-raster conversion from main ac5eaaa8. Keep this independent
// of the production compiler so all register bits and rounding stay observable.
namespace material_oracle {
using namespace ps2::renderer;
namespace hw=ps2::renderer::gpu::hw;
inline constexpr unsigned kMipWords=8;
std::uint32_t z_max(std::uint32_t psm) {
    switch (psm) {
    case PSMZ24: return 0xFFFFFFu;
    case PSMZ16: case PSMZ16S: return 0xFFFFu;
    default: return 0xFFFFFFFFu;
    }
}

std::uint32_t mip_top_of(const std::uint32_t *mip) {
    if (!mip[0]) return 0;
    const std::uint32_t mxl = std::min((mip[0] >> 1) & 7u, 6u), mmin = (mip[0] >> 5) & 7u;
    if (mxl == 0 || mmin < 2) return 0;
    if (mip[0] & 1u) {
        const auto k = static_cast<int>(((mip[0] >> 16) & 0xfffu) ^ 0x800u) - 0x800;
        if (k <= 0) return 0;
        const unsigned rounding = (mmin & 1u) ? 15u : 8u;
        return std::min((unsigned(k) + rounding) / 16u, mxl);
    }
    return mxl;
}

std::uint32_t scissor_pair(std::uint64_t pair) {
    return static_cast<std::uint32_t>(pair)&0x07ff07ffu;
}

std::uint32_t make_setup(const MaterialState &st, std::uint64_t attr, std::uint32_t *w, const Context *material) {
    const Context &c = material ? *material : st.ctx[(attr >> 9) & 1u];
    std::uint32_t flags = 0;
    if (attr & 0x8u) flags |= 1u;
    if (attr & 0x10u) flags |= 2u;
    if (attr & 0x20u) flags |= 4u;
    if (attr & 0x40u) flags |= 8u;
    if (attr & 0x100u) flags |= 16u;
    if ((c.zbuf >> 32) & 1u) flags |= 32u;
    if (c.test & 1u) flags |= 64u;
    if ((c.test >> 14) & 1u) flags |= 128u;
    if ((c.test >> 15) & 1u) flags |= 256u;
    if ((c.test >> 16) & 1u) flags |= 512u;
    if (st.pabe & 1u) flags |= 1024u;
    if (st.colclamp & 1u) flags |= 2048u;
    if (c.fba & 1u) flags |= 4096u;
    if ((c.tex0 >> 34) & 1u) flags |= 8192u;
    if ((c.tex1 >> 5) & 1u) flags |= 16384u;
    if ((st.texa >> 15) & 1u) flags |= 32768u;
    if (st.dthe & 1u) flags |= 65536u;
    const std::uint32_t zpsm = 0x30u | (static_cast<std::uint32_t>(c.zbuf >> 24) & 0xFu);
    using Raster = hw::SceneRasterState;
    w[Raster::draw_flags] = flags;
    w[1] = 0;
    w[Raster::target_width] = c.native_width;
    w[Raster::color_psm] = static_cast<std::uint32_t>(c.frame >> 24) & 0x3Fu;
    w[Raster::color_write_mask] = static_cast<std::uint32_t>(c.frame >> 32);
    w[5] = 0;
    w[Raster::depth_psm] = zpsm;
    w[Raster::test_blend_sample_modes] = (static_cast<std::uint32_t>(c.test >> 1) & 7u) | ((static_cast<std::uint32_t>(c.test >> 12) & 3u) << 4) |
           ((static_cast<std::uint32_t>(c.test >> 17) & 3u) << 8) | ((static_cast<std::uint32_t>(c.alpha) & 0xFFu) << 12) |
           ((static_cast<std::uint32_t>(c.tex0 >> 35) & 3u) << 20) | ((static_cast<std::uint32_t>(c.clamp) & 0xFu) << 24) |
           ((static_cast<std::uint32_t>(st.scanmsk) & 3u) << 28);
    w[Raster::alpha_reference_dither] = static_cast<std::uint32_t>(c.test >> 4) & 0xFFu;
    w[Raster::blend_fixed_alpha_dither] = static_cast<std::uint32_t>(c.alpha >> 32) & 0xFFu;
    // The native material keeps all sixteen signed DIMX cells with the
    // original AREF/FIX bytes. Each register nibble contributes three bits.
    if (st.dthe & 1u)
        for (unsigned cell=0;cell<16;++cell)
            w[Raster::alpha_reference_dither+cell/8] |= std::uint32_t((st.dimx>>(cell*4))&7u) << (8+(cell%8)*3);
    w[Raster::scissor_x] = scissor_pair(c.scissor);
    w[Raster::scissor_y] = scissor_pair(c.scissor>>32);
    w[12] = w[13] = 0;
    w[Raster::texture_psm] = static_cast<std::uint32_t>(c.tex0 >> 20) & 0x3Fu;
    w[Raster::texture_log2_extent] = std::min<std::uint32_t>(static_cast<std::uint32_t>(c.tex0 >> 26) & 0xFu, 10u) | (std::min<std::uint32_t>(static_cast<std::uint32_t>(c.tex0 >> 30) & 0xFu, 10u) << 8);
    w[Raster::palette_offset] = static_cast<std::uint32_t>(c.tex0 >> 51) & 0xFu;
    w[Raster::palette_flags] = static_cast<std::uint32_t>(c.tex0 >> 56) & 0x1Fu;
    w[Raster::wrap_x] = (static_cast<std::uint32_t>(c.clamp >> 4) & 0x3FFu) | ((static_cast<std::uint32_t>(c.clamp >> 14) & 0x3FFu) << 16);
    w[Raster::wrap_y] = (static_cast<std::uint32_t>(c.clamp >> 24) & 0x3FFu) | ((static_cast<std::uint32_t>(c.clamp >> 34) & 0x3FFu) << 16);
    w[Raster::texture_alpha] = (static_cast<std::uint32_t>(st.texa) & 0xFFu) | ((static_cast<std::uint32_t>(st.texa >> 32) & 0xFFu) << 8);
    w[Raster::fog_rgb] = static_cast<std::uint32_t>(st.fogcol) & 0xFFFFFFu;
    w[22] = 0;
    w[Raster::maximum_depth] = z_max(zpsm);
    w[Raster::texture_color_mask] = 0xFFFFFFFFu;
    return flags;
}

// Mipmap sampling policy; all level images have explicit immutable source owners.

std::uint32_t make_mip(const MaterialState &st, std::uint64_t attr, std::uint32_t *m, const Context *material) {
    std::fill(m, m + kMipWords, 0u);
    if (!(attr & 0x10u)) return 0;
    const Context &c = material ? *material : st.ctx[(attr >> 9) & 1u];
    const std::uint32_t lcm = c.tex1 & 1u, mxl = std::min<std::uint32_t>(static_cast<std::uint32_t>(c.tex1 >> 2) & 7u, 6u), mmag = static_cast<std::uint32_t>(c.tex1 >> 5) & 1u;
    const std::uint32_t mmin = static_cast<std::uint32_t>(c.tex1 >> 6) & 7u, l = static_cast<std::uint32_t>(c.tex1 >> 19) & 3u, kraw = static_cast<std::uint32_t>(c.tex1 >> 32) & 0xFFFu;
    const bool min_linear = mmin == 1 || mmin >= 4, levels = mxl > 0 && mmin >= 2;
    if (mmag == (min_linear ? 1u : 0u) && !levels) return 0;
    m[0] = 0x80000000u | lcm | (mxl << 1) | (mmag << 4) | (mmin << 5) | (l << 8) | (kraw << 16);
    return mip_top_of(m);
}
} // namespace material_oracle
