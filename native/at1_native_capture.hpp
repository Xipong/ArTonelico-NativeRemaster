#pragma once
#include "at1_backdrop_layout.hpp"
#include "at1_display_resources.hpp"

namespace at1::display_resources {
// Consecutive tiles in the backdrop buffer's row-major tile order.
struct CaptureSpan {
    Lease resources;
    SurfaceId color;
    unsigned first_tile{},count{};
    bool valid() const noexcept {
        return resources && resources->object && resources->epoch && resources->lifetime &&
            resources->spec==SurfaceSpec{backdrop::width,backdrop::height,ColorFormat::rgb8,DepthFormat::unsigned16} &&
            color && (color==resources->colors[0] || color==resources->colors[1]) &&
            first_tile<backdrop::tile_count && count && count<=backdrop::tile_count-first_tile;
    }
};
}
