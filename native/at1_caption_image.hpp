#pragma once

#include "at1_screen_source.hpp"
#include "at1_tim2_transfer.hpp"
#include <bit>
#include <stdexcept>
#include <vector>

namespace ps2::at1_caption_image {
struct Image {
    unsigned width{}, height{}, scale{};
    std::vector<std::uint8_t> pixels;
};

inline Image prepare(const ::at1::native_ui::Canvas &canvas) {
    const auto width=canvas.width*canvas.raster_scale, height=canvas.height*canvas.raster_scale;
    if(!width || !height || width>=1024 || height>=1024 || canvas.rgba.size()!=std::size_t(width)*height)
        throw std::runtime_error("Invalid source caption ink for screen image");
    Image out{std::bit_ceil(width+1),std::bit_ceil(height+1),canvas.raster_scale,{}};
    out.pixels.resize(std::size_t(out.width)*out.height*4);
    for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x) {
        const auto color=canvas.rgba[std::size_t(y)*width+x];
        const auto offset=(std::size_t(y)*out.width+x)*4;
        for(unsigned c=0;c<4;++c)out.pixels[offset+c]=std::uint8_t(color>>(c*8));
    }
    return out;
}

inline ::at1::hud_source::TextureSource texture_source(unsigned width,unsigned height,
        at1_tim2_transfer::SourceIdentity source,const screen_source::Draw &draw) {
    constexpr auto texture_function=(1ull<<34)|(3ull<<35);
    const auto tex0=(draw.texture.tex0&texture_function)|(std::uint64_t((width+63)/64)<<14)|
        (std::uint64_t(std::countr_zero(width))<<26)|(std::uint64_t(std::countr_zero(height))<<30);
    return {tex0,{source.object,source.part,source.bank},{},0};
}

inline ::at1::hud_source::TextureSource texture(Cpu &cpu,const Image &image,
        at1_tim2_transfer::SourceIdentity source,const screen_source::Draw &draw) {
    if(!at1_tim2_transfer::published(source) &&
       !at1_tim2_transfer::publish(cpu,draw.context,{source,image.width,image.height,0,image.pixels}))
        throw std::runtime_error("Native caption image publication failed");
    return texture_source(image.width,image.height,source,draw);
}

inline bool paint(Cpu &cpu,const Image &image,at1_tim2_transfer::SourceIdentity source,
                  std::array<unsigned,4> uv,screen_source::Draw &draw) {
    if(uv[2]>=image.width*16 || uv[2]>0x3fff || uv[3]>=image.height*16 || uv[3]>0x3fff)return false;
    draw.paint=screen_source::ImagePaint{texture(cpu,image,source,draw),uv};
    return true;
}

inline bool paint(Cpu &cpu,const Image &image,at1_tim2_transfer::SourceIdentity source,
                  unsigned u,unsigned v,screen_source::Draw &draw) {
    const auto &a=draw.vertices[0],&b=draw.vertices[1];
    const auto u_origin=u*16,v_origin=v*16;
    if(a.u<u_origin || a.v<v_origin || a.u>=b.u || a.v>=b.v)return false;
    return paint(cpu,image,source,{(a.u-u_origin)*image.scale,(a.v-v_origin)*image.scale,
                                  (b.u-u_origin)*image.scale,(b.v-v_origin)*image.scale},draw);
}
}
