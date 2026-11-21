#pragma once
// UI retirement tests record the WGPU submission boundary, not raster pixels.
#include "gs/gs.hpp"
#include "at1_atlas_dma.hpp"
#include "at1_model_transport.hpp"
#include "at1_scene_capture.hpp"
#include "at1_scene_provenance.hpp"
namespace ps2::gs {
inline unsigned legacy_draws{};
inline constexpr bool gpu_on(){return true;}
inline void (*title_replay)(const State&,const Vertex*)=nullptr;
inline void (*fmv_kick)(const State&,const Vertex*)=nullptr;
namespace gpu { inline void draw(const State&,const Vertex*,int){++legacy_draws;} }
}
