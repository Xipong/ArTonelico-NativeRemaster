#pragma once
// White-box probes share the production private contracts and link the same
// independent display translation units as PLAYER.
#include "render/gpu/display/source.hpp"
#include "render/gpu/display/window_ui.hpp"
#include "render/gpu/display/presentation.hpp"
#include "render/gpu/display/surface.hpp"
#include "render/gpu/display/capture.hpp"
#include "legacy_scene_primitive.hpp"

namespace ps2::renderer::gpu::fixture_data {
// Fixture RGB bytes are converted before entering the production upload owner.
inline void upload_rgb24(std::uint64_t color,unsigned width,unsigned height,
                         std::span<const std::uint8_t> rgb) {
    if(rgb.size()!=std::size_t(width)*height*3)
        throw std::invalid_argument("invalid fixture RGB dimensions");
    auto pixels=std::make_shared<std::vector<std::uint32_t>>(rgb.size()/3);
    for(std::size_t i=0;i<pixels->size();++i)
        (*pixels)[i]=std::uint32_t(rgb[3*i])|(std::uint32_t(rgb[3*i+1])<<8)|(std::uint32_t(rgb[3*i+2])<<16);
    upload_surface_pixels(color,width,height,std::move(pixels),false,{});
}
}
