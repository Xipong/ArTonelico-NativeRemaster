#pragma once
#include "at1_display_resources.hpp"
#include <cstdint>

namespace at1::display_resources {
inline constexpr unsigned capture_tile_size=16;
inline constexpr unsigned capture_tile_bytes=capture_tile_size*capture_tile_size*3;
struct CaptureTile {
    Lease resources;
    SurfaceId color;
    std::uint32_t x{},y{};
    bool valid() const noexcept {
        return resources && resources->object && resources->epoch && resources->lifetime &&
            resources->spec==SurfaceSpec{640,448,ColorFormat::rgb8,DepthFormat::unsigned16} &&
            color && (color==resources->colors[0] || color==resources->colors[1]) &&
            x<640 && y<448 && !(x%capture_tile_size) && !(y%capture_tile_size);
    }
};
}
