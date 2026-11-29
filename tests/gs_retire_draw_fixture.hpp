#pragma once
// UI retirement tests record the WGPU submission boundary, not raster pixels.
#include "gs/gs.hpp"
#include "at1_new_game_transition.hpp"
#include "at1_scene_capture.hpp"
#include "at1_scene_provenance.hpp"
#include <cstdlib>
namespace ps2::gs {
inline unsigned legacy_draws{};
inline constexpr bool gpu_on(){return true;}
inline bool g_title_skip_uploads=false;
inline const at1_new_game_transition::OldBand *g_new_game_band_kick{};
inline void report_new_game_band(const char *,unsigned) { std::abort(); }
namespace gpu {
inline void draw(const State&,const Vertex*,int){++legacy_draws;}
inline bool draw_authored_rgb24_band(const State &,const Vertex *,std::span<const std::uint8_t>,bool) { std::abort(); }
}
}
