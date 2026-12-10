#pragma once

#include "at1_capture_source.hpp"
#include "at1_screen_source.hpp"
#include "at1_texture_manager.hpp"

namespace ps2::screen_source {
inline constexpr bool surface_index(unsigned index) {return index-2u<3u;}
// Reserved entries name owned render surfaces. All other entries use the
// image and palette published for their source descriptor.
inline void bind_texture(Draw &draw, unsigned index) {
    if (index == 4) {
        at1_capture_source::texture(draw);
        return;
    }
    constexpr auto first = at1_texture_manager::descriptors, stride = at1_texture_manager::stride;
    if (index > (kRamSize - first - stride) / stride)
        throw std::runtime_error("Screen image descriptor exceeds RAM");
    const auto descriptor = first + index * stride;
    const auto policy = ld64(descriptor + 32);
    draw.texture.tex0 = policy & scene_source::material_texture_fields;
    if (index == 2 || index == 3) {
        draw.texture.surface = at1_display_source::texture_descriptor(index).value;
        draw.surface_lease = at1_display_source::owner.current();
    } else {
        draw.texture.image = at1_texture_manager::image_source(descriptor);
        draw.texture.palette = at1_texture_manager::palette_source(descriptor, policy);
    }
    if (!::at1::hud_source::valid(draw.texture) || (draw.texture.surface && !draw.surface_lease))
        throw std::runtime_error("Screen image has no native owner");
}
} // namespace ps2::screen_source
