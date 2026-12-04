#pragma once

#include <array>
#include <span>
#include "at1/effect_wave.hpp"
#include "at1/vulkan_scene.hpp"

namespace at1::vulkan_scene {

// Plane-to-output projection (clip units). For the billboard case depth is
// constant, but the two basis vectors may translate, rotate, scale or flip
// the effect independently of the render target's physical sample grid.
struct PlaneTransform {
    float x{}, y{}, xx{}, xy{}, yx{}, yy{}, depth{};
};

// Flatten a complete authored wave into one triangle-list draw. Independent
// textures and render targets still belong to the caller's ordered passes.
bool project_wave(std::span<const effect_wave::Strip> source, const PlaneTransform &plane,
                  std::array<float,4> tint, std::span<Vertex> output) noexcept;

} // namespace at1::vulkan_scene
