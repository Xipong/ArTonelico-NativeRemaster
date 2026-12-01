#pragma once

namespace at1::backdrop {
inline constexpr unsigned width=640,height=448,tile=16,band_height=32;
inline constexpr unsigned pixel_bytes=3,tile_bytes=tile*tile*pixel_bytes,rgb_bytes=width*height*pixel_bytes;
inline constexpr unsigned columns=width/tile,rows=height/tile,tile_count=columns*rows;
inline constexpr unsigned band_tiles=columns*band_height/tile;
inline constexpr unsigned descriptor=0xadec20,display=0xade9c0;
inline constexpr unsigned current_offset=0x6b640,old_offset=0x183640;
}
