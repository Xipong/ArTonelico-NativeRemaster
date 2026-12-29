#pragma once
#include "state.hpp"
#include "surface_control.hpp"

namespace ps2::renderer::gpu::detail {
extern SurfaceControl g_surface_control;
extern At1VkTextureFormat g_surface_format;
}
namespace ps2::renderer::gpu {
bool select_surface_programs();
bool prepare_surface_resources();
}
