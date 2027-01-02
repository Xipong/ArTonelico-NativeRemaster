#pragma once

#include "at1_screen_source.hpp"
#include "at1_tim2_transfer.hpp"
#include "ps2/texture_atlas.hpp"
#include <stdexcept>
#include <vector>

namespace ps2::at1_caption_image {
struct Image {
    unsigned width{}, height{}, scale{};
    std::vector<std::uint8_t> pixels;
    unsigned texture_width() const { return width; }
    unsigned texture_height() const { return height; }
    unsigned raster_scale() const { return scale; }
};

using PreparedImage=texture_atlas::SparseRgba;
inline PreparedImage prepare(const ::at1::native_ui::Canvas &canvas) {
    return PreparedImage::prepare(canvas.width,canvas.height,canvas.raster_scale,canvas.rgba);
}

inline ::at1::hud_source::TextureSource texture_source(unsigned width,unsigned height,
        scene_source::ImageSource source,const screen_source::Draw &draw) {
    constexpr auto texture_function=(1ull<<34)|(3ull<<35);
    const auto tex0=(draw.texture.tex0&texture_function)|(std::uint64_t((width+63)/64)<<14)|
        gs::tex0_image(width,height,gs::PSMCT32);
    return {tex0,source,{},0};
}

inline ::at1::hud_source::TextureSource texture(Cpu &cpu,const Image &image,
        scene_source::ImageSource source,const screen_source::Draw &draw) {
    if(!at1_tim2_transfer::published(source) &&
       !at1_tim2_transfer::publish(cpu,draw.context,{source,image.width,image.height,0,image.pixels}))
        throw std::runtime_error("Native caption image publication failed");
    return texture_source(image.width,image.height,source,draw);
}

inline ::at1::hud_source::TextureSource texture(Cpu &cpu,const PreparedImage &image,
        scene_source::ImageSource source,const screen_source::Draw &draw) {
    if(!at1_tim2_transfer::published(source)) {
        const auto pixels=image.expand();
        if(!at1_tim2_transfer::publish(cpu,draw.context,{source,image.texture_width(),image.texture_height(),0,pixels}))
            throw std::runtime_error("Native caption image publication failed");
    }
    return texture_source(image.texture_width(),image.texture_height(),source,draw);
}

template<class CaptionImage>
inline bool paint(Cpu &cpu,const CaptionImage &image,scene_source::ImageSource source,
                  std::array<unsigned,4> uv,screen_source::Draw &draw) {
    if(uv[2]>=image.texture_width()*16 || uv[2]>0x3fff || uv[3]>=image.texture_height()*16 || uv[3]>0x3fff)return false;
    draw.paint=screen_source::ImagePaint{texture(cpu,image,source,draw),uv};
    return true;
}

template<class CaptionImage>
inline bool paint(Cpu &cpu,const CaptionImage &image,scene_source::ImageSource source,
                  unsigned u,unsigned v,screen_source::Draw &draw) {
    const auto &a=draw.vertices[0],&b=draw.vertices[1];
    const auto u_origin=u*16,v_origin=v*16;
    if(a.u<u_origin || a.v<v_origin || a.u>=b.u || a.v>=b.v)return false;
    return paint(cpu,image,source,{(a.u-u_origin)*image.raster_scale(),(a.v-v_origin)*image.raster_scale(),
                                  (b.u-u_origin)*image.raster_scale(),(b.v-v_origin)*image.raster_scale()},draw);
}
}
