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

// Keep the first texel continuous, then use a smooth vertical light field
// instead of dragging one scanline across the full surround. Interpolate
// between adjacent eight-row averages at their centers. Only sample the
// outer column: reflecting labels or other UI here would duplicate artwork.
// Match backdrop_surround.glsl, including the integer blend and rounding.
inline constexpr unsigned surround_fade=96,surround_soften=6;
inline constexpr std::array<unsigned,3> surround_color{12,16,26};
struct BandRows { unsigned first,count; };
constexpr BandRows band_rows(unsigned top,unsigned side) noexcept {
    // RGB24 is tiled. The adjacent averages reach one tile row beyond a
    // band, so an edited guest band must also retain those rows in order.
    const auto first=side && top ? top-tile : top;
    const auto end=std::min(top+band_height+(side ? tile : 0),height);
    return {first,end-first};
}
template<class Read> constexpr unsigned surround_light(unsigned y,Read sample) {
    const unsigned knot=(y+4)/8*8,phase=2*((y+4)%8)+1;
    const unsigned low=knot ? knot-8 : 0,high=std::min(knot,height-8);
    unsigned a=0,b=0;
    for(unsigned i=0;i<8;++i) {
        a+=sample(low+i);
        b+=sample(high+i);
    }
    return (a*(16-phase)+b*phase+64)/128;
}
constexpr unsigned surround_blend(unsigned source,unsigned channel,unsigned fade) noexcept {
    return (source*(surround_fade-fade)+surround_color[channel]*fade)/surround_fade;
}
constexpr unsigned surround_sample(unsigned edge,unsigned light,unsigned channel,unsigned distance) noexcept {
    const auto soften=std::min(distance,surround_soften);
    const auto source=(edge*(surround_soften-soften)+light*soften+surround_soften/2)/surround_soften;
    return surround_blend(source,channel,std::min(distance,surround_fade));
}
// Repeat a whole RGB24 pixel, then double the initialized prefix with
// nonoverlapping copies. Used for both clamped edges and the fully faded apron.
inline void fill_pixels(std::uint8_t *dst,unsigned count,const std::uint8_t *color) {
    if(!count)return;
    std::memcpy(dst,color,pixel_bytes);
    for(unsigned done=1;done<count;) {
        const auto n=std::min(done,count-done);
        std::memcpy(dst+done*pixel_bytes,dst,n*pixel_bytes);
        done+=n;
    }
}
// Tiles start at band_rows(top,side).first. The published descriptor itself
// remains a single strip, with the original 640 columns byte-for-byte intact.
inline std::vector<std::uint8_t> linear_image(const std::uint8_t *tiles,unsigned top,unsigned stride,unsigned side) {
    std::vector<std::uint8_t> result(std::size_t(stride)*band_height*pixel_bytes);
    const auto first=band_rows(top,side).first;
    const auto pixel=[&](unsigned x,unsigned y) {
        const auto row=y-first;
        return tiles+((row/tile)*columns+x/tile)*tile_bytes+((row%tile)*tile+x%tile)*pixel_bytes;
    };
    for(unsigned row=0;row<band_height;++row) {
        auto *line=result.data()+std::size_t(row)*stride*pixel_bytes;
        for(unsigned x=0;x<width;x+=tile)
            std::memcpy(line+(side+x)*pixel_bytes,pixel(x,top+row),tile*pixel_bytes);
        const auto ramp=std::min(side,surround_fade);
        const auto softened=std::min(ramp,surround_soften);
        if(side)for(unsigned c=0;c<pixel_bytes;++c) {
            for(const auto x:{0u,width-1}) {
                const auto light=surround_light(top+row,[&](unsigned y){return pixel(x,y)[c];});
                const auto edge=line[pixel_bytes*(x+side)+c];
                const auto column=[&](unsigned d){return x ? width+side+d : side-1-d;};
                for(unsigned d=0;d<softened;++d)
                    line[pixel_bytes*column(d)+c]=surround_sample(edge,light,c,d);
                // After softening, only the averaged light affects the ramp.
                for(unsigned d=softened;d<ramp;++d)
                    line[pixel_bytes*column(d)+c]=surround_blend(light,c,d);
            }
        }
        if(side>surround_fade) {
            constexpr std::array<std::uint8_t,3> solid{surround_color[0],surround_color[1],surround_color[2]};
            fill_pixels(line,side-surround_fade,solid.data());
            const auto right=width+side+surround_fade;
            fill_pixels(line+right*pixel_bytes,stride-right,solid.data());
        } else {
            const auto end=width+2*side;
            fill_pixels(line+end*pixel_bytes,stride-end,line+(end-1)*pixel_bytes);
        }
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
