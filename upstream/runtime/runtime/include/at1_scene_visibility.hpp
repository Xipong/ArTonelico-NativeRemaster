#pragma once
#include "at1_camera_projection.hpp"
#include "ps2/scene_aperture.hpp"

namespace ps2 {
// Authored 640x448 raster, GS 12.4 origin and extra traversal margins.
// The vertical margin is 8/45 of the source height.
inline constexpr camera_projection::SceneAperture at1_scene_aperture{
    640,448,1728*16,1824*16,64,448*8,45
};
}
