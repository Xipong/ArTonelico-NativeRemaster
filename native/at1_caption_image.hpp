#pragma once

#include "at1_screen_source.hpp"
#include "at1_tim2_transfer.hpp"
#include <algorithm>
#include <bit>
#include <span>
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

// Retained caption art needs the original GPU extent (including its zero
// sampling border), not a second dense copy of the complete padded texture
// in CPU memory. Keep only the authored nonzero row extents, losslessly.
// A missing publication expands to the same CT32 bytes, never on a warm draw.
class PreparedImage {
    unsigned width{}, height{}, scale{};
    struct Row { unsigned offset{}, size{}; }; // in bytes of the GPU image
    std::vector<Row> rows;
    std::vector<std::uint8_t> pixels;
    friend PreparedImage prepare(const ::at1::native_ui::Canvas &);
public:
    unsigned texture_width() const { return width; }
    unsigned texture_height() const { return height; }
    unsigned raster_scale() const { return scale; }

    std::vector<std::uint8_t> expand() const {
        std::vector<std::uint8_t> out(std::size_t(width)*height*4);
        std::size_t offset=0;
        for (const auto &row:rows) {
            std::copy_n(pixels.data()+offset,row.size,out.data()+row.offset);
            offset+=row.size;
        }
        return out;
    }
};

inline PreparedImage prepare(const ::at1::native_ui::Canvas &canvas) {
    const auto width=canvas.width*canvas.raster_scale, height=canvas.height*canvas.raster_scale;
    if(!width || !height || width>=1024 || height>=1024 || canvas.rgba.size()!=std::size_t(width)*height)
        throw std::runtime_error("Invalid source caption ink for screen image");
    PreparedImage out;
    out.width=std::bit_ceil(width+1);out.height=std::bit_ceil(height+1);out.scale=canvas.raster_scale;
    std::size_t bytes=0;
    out.rows.reserve(height);
    for(unsigned y=0;y<height;++y) {
        const auto row=std::span(canvas.rgba).subspan(std::size_t(y)*width,width);
        const auto left=std::find_if(row.begin(),row.end(),[](auto p){return p!=0;});
        if(left==row.end())continue;
        const auto right=std::find_if(row.rbegin(),row.rend(),[](auto p){return p!=0;}).base();
        const auto offset=unsigned(left-row.begin());
        const auto size=unsigned(right-left)*4;
        out.rows.push_back({(y*out.width+offset)*4,size});bytes+=size;
    }
    out.pixels.resize(bytes);
    std::size_t offset=0;
    for (const auto &row:out.rows) {
        const auto y=row.offset/(out.width*4),x=row.offset/4%out.width;
        for(unsigned i=0;i<row.size/4;++i) {
            const auto color=canvas.rgba[std::size_t(y)*width+x+i];
            for(unsigned c=0;c<4;++c)out.pixels[offset++]=std::uint8_t(color>>(c*8));
        }
    }
    return out;
}

inline ::at1::hud_source::TextureSource texture_source(unsigned width,unsigned height,
        scene_source::ImageSource source,const screen_source::Draw &draw) {
    constexpr auto texture_function=(1ull<<34)|(3ull<<35);
    const auto tex0=(draw.texture.tex0&texture_function)|(std::uint64_t((width+63)/64)<<14)|
        (std::uint64_t(std::countr_zero(width))<<26)|(std::uint64_t(std::countr_zero(height))<<30);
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
