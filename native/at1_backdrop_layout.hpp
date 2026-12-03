#pragma once
#include <algorithm>
#include <array>

namespace at1::backdrop {
inline constexpr unsigned width=640,height=448,tile=16,band_height=32;
inline constexpr unsigned pixel_bytes=3,tile_bytes=tile*tile*pixel_bytes,rgb_bytes=width*height*pixel_bytes;
inline constexpr unsigned columns=width/tile,rows=height/tile,tile_count=columns*rows;
inline constexpr unsigned band_view_width=1024;
// Reserve the last texel for the right endpoint's half-texel phase.
inline constexpr unsigned band_padding=(band_view_width-width)/2-1;
inline constexpr unsigned band_tiles=columns*band_height/tile;
inline constexpr unsigned descriptor=0xadec20,display=0xade9c0;
inline constexpr unsigned current_offset=0x6b640,old_offset=0x183640;

// Sample only the authored edge so labels or art within the backdrop do not
// repeat in the apron. The surround fades towards a common dark UI color.
inline constexpr unsigned surround_fade=96;
inline constexpr std::array<unsigned,3> surround_color{12,16,26};
constexpr unsigned surround_sample(unsigned edge,unsigned channel,unsigned distance) noexcept {
    const auto fade=std::min(distance,surround_fade);
    return (edge*(surround_fade-fade)+surround_color[channel]*fade)/surround_fade;
}
}
