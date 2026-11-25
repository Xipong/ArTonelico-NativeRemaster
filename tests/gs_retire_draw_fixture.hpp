#pragma once
// UI retirement tests record the WGPU submission boundary, not raster pixels.
#include "gs/gs.hpp"
#include "at1_atlas_dma.hpp"
#include "at1_model_transport.hpp"
#include "at1_new_game_transition.hpp"
#include "at1_scene_capture.hpp"
#include "at1_scene_provenance.hpp"
#include <cstdlib>
namespace ps2::gs {
inline unsigned legacy_draws{};
inline constexpr bool gpu_on(){return true;}
inline void (*title_replay)(const State&,const Vertex*)=nullptr;
inline void (*fmv_kick)(const State&,const Vertex*)=nullptr;
inline const at1_new_game_transition::OldBand *g_new_game_band_kick{};
inline void report_new_game_band(const char *,unsigned) { std::abort(); }
namespace gpu {
inline void draw(const State&,const Vertex*,int){++legacy_draws;}
inline bool draw_authored_rgb24_band(const State &,const Vertex *,std::span<const std::uint8_t>) { std::abort(); }
}
}
