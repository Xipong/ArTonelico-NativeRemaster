#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <vector>

namespace at1::backdrop {
inline constexpr unsigned width=640,height=448,tile=16,band_height=32;
inline constexpr unsigned pixel_bytes=3,tile_bytes=tile*tile*pixel_bytes,rgb_bytes=width*height*pixel_bytes;
inline constexpr unsigned columns=width/tile,rows=height/tile,tile_count=columns*rows;
inline constexpr unsigned band_view_width=1024;
// Reserve the last texel for the right endpoint's half-texel phase.
inline constexpr unsigned band_padding=(band_view_width-width)/2-1;
inline unsigned texture_width(std::uint64_t tex0) noexcept {
    const auto exponent=unsigned((tex0>>26)&15u);
    if(((tex0>>20)&63u)!=1u || ((tex0>>30)&15u)!=5u || (exponent!=10 && exponent!=11))return 0;
    return 1u<<exponent;
}
inline constexpr unsigned band_tiles=columns*band_height/tile;
inline constexpr unsigned descriptor=0xadec20,display=0xade9c0;
// The capture and every visual reader of its guest grid use these exact
// integer texel coordinates, including sample zero at supersampled densities.
struct CaptureChart {
    unsigned physical_width{},physical_height{},scale{};
    float x_scale{};
    bool operator==(const CaptureChart &) const = default;
    unsigned sample_x(unsigned x) const {
        const float px=(float(x*scale)+.5f)/float(scale);
        const float projected=x_scale*px+.5f*(1.f-x_scale)*float(width);
        return std::min(unsigned(projected*float(physical_width)/float(width)),physical_width-1);
    }
    unsigned sample_y(unsigned y) const {
        const float py=(float(y*scale)+.5f)/float(scale);
        return std::min(unsigned(py*float(physical_height)/float(height)),physical_height-1);
    }
};
inline constexpr unsigned current_offset=0x6b640,old_offset=0x183640;

// Sample only the authored edge so labels or art within the backdrop do not
// repeat in the apron. The surround fades towards a common dark UI color.
inline constexpr unsigned surround_fade=96;
inline constexpr std::array<unsigned,3> surround_color{12,16,26};
constexpr unsigned surround_sample(unsigned edge,unsigned channel,unsigned distance) noexcept {
    const auto fade=std::min(distance,surround_fade);
    return (edge*(surround_fade-fade)+surround_color[channel]*fade)/surround_fade;
}
// Row-major RGB24 is the published descriptor representation; the original
// buffer and the retained GPU capture both store 16x16 tiles in row order.
inline std::vector<std::uint8_t> linear_image(const std::uint8_t *tiles,unsigned rows,unsigned stride,unsigned side) {
    std::vector<std::uint8_t> result(std::size_t(stride)*rows*pixel_bytes);
    for(unsigned row=0;row<rows;++row) {
        auto *line=result.data()+std::size_t(row)*stride*pixel_bytes;
        for(unsigned col=0;col<columns;++col) {
            const auto offset=((row/tile)*columns+col)*tile_bytes+(row%tile)*tile*pixel_bytes;
            std::memcpy(line+(side+col*tile)*pixel_bytes,tiles+offset,tile*pixel_bytes);
        }
        for(unsigned x=0;x<side;++x)for(unsigned c=0;c<pixel_bytes;++c) {
            line[pixel_bytes*x+c]=surround_sample(line[pixel_bytes*side+c],c,side-1-x);
            line[pixel_bytes*(width+side+x)+c]=surround_sample(line[pixel_bytes*(width+side-1)+c],c,x);
        }
        for(unsigned x=width+2*side;x<stride;++x)
            std::memcpy(line+pixel_bytes*x,line+pixel_bytes*(width+2*side-1),pixel_bytes);
    }
    return result;
}

// Canonical linear 0x00BBGGRR surface for authored or mixed capture bytes.
inline void decode_surface(const std::uint8_t *tiles,std::uint32_t *words) {
    for(unsigned y=0;y<height;++y)
        for(unsigned x=0;x<width;++x) {
            const auto *p=tiles+((y/tile)*columns+x/tile)*tile_bytes+
                ((y%tile)*tile+x%tile)*pixel_bytes;
            words[y*width+x]=p[0]|(unsigned(p[1])<<8)|(unsigned(p[2])<<16);
        }
}

}
