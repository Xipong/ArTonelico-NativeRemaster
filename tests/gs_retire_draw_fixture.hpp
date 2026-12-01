#pragma once
#include "at1_scene_source.hpp"
// UI retirement tests record the WGPU submission boundary, not raster pixels.
#include "gs/gs.hpp"
#include "gs/clut_comparators.hpp"
#include "at1_scene_capture.hpp"
#include "at1_scene_provenance.hpp"
#include <cstdlib>
namespace ps2::gs {
inline unsigned legacy_draws{};
inline ClutComparators g_clut_comparators{};
inline constexpr bool gpu_on(){return true;}
namespace gpu {
inline void draw(const State&,const Vertex*,int){++legacy_draws;}
}
}
