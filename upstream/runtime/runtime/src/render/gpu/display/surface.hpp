#pragma once
#include "state.hpp"

namespace ps2::renderer::gpu::detail {
enum class SurfaceRecovery : unsigned { none, swapchain, surface };
extern std::atomic<SurfaceRecovery> g_surface_recovery;
extern At1VkTextureFormat g_surface_format;
void request_surface_recovery(SurfaceRecovery);
}
namespace ps2::renderer::gpu {
bool select_surface_programs();
bool prepare_surface_resources();
}
