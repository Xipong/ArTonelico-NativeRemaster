#pragma once

#include "at1/hse_geometry.hpp"
#include "at1/vulkan_wave.hpp"

namespace at1::vulkan_scene {

// The plane maps HSE author pixels to its target (e.g. an intermediate effect
// surface). Texture identity remains on the quad; the producer resolves it
// to an immutable material before issuing the ordered draw.
bool project_hse_quad(const hse_geometry::Quad &quad, const PlaneTransform &plane,
                      std::array<float,4> tint, std::span<Vertex,6> output) noexcept;

} // namespace at1::vulkan_scene
