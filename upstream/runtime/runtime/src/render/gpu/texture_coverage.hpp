#pragma once
#include "native_pc_material.hpp"

namespace ps2::renderer::gpu::hw::texture_coverage {

// Transparent taps have no authored colour contribution only under this
// specific source-over equation. Alpha still participates in AREF and depth.
inline bool zero_opacity_is_inert(const pc_material::AuthoredRaster &raster) noexcept {
    return !(raster.flags&1024u) && raster.color_mask==7 && !raster.partial_mask && raster.blends_rgb() &&
        raster.blend_a==0 && raster.blend_b==1 && raster.blend_c==0 && raster.blend_d==1 &&
        raster.alpha==pc_material::AlphaCompare::greater_equal && raster.reference>0 && raster.alpha_fail==1 &&
        (raster.texture_opacity==pc_material::TextureOpacity::modulate ||
         raster.texture_opacity==pc_material::TextureOpacity::replace);
}

// Decide at material preparation, before selecting a shader. Screen and
// world images use the same test. Replacement images, alternate levels and
// rendered surfaces have independent sampling contracts.
inline constexpr unsigned filter_padding=1u<<16;
inline void prepare(unsigned &flags,const pc_material::AuthoredRaster &raster) noexcept {
    constexpr unsigned required=2u|16u|16384u; // textured, fixed UV, linear
    if((flags&required)==required && zero_opacity_is_inert(raster))
        flags|=filter_padding;
}

} // namespace ps2::renderer::gpu::hw::texture_coverage
