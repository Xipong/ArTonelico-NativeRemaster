#pragma once

#include "at1/visual_scene.hpp"

namespace ps2::renderer::gpu {

// The ordered source seal publishes both the visual recipe and any proof
// already produced by a physical reader of that exact color generation.
struct VisualPublication {
    std::uint64_t picture{}, layout{}, continuity{};
    ::at1::vulkan_scene::VisualTarget::Lease target{};
    // Null only for an ordered physical color receipt with current pixels.
    ::at1::vulkan_scene::VisualScene::Lease scene{};
    bool source_pixels_current{};
    std::optional<std::int64_t> fixed_sample_ns{};
    std::uint64_t source_content{};
    ::at1::vulkan_scene::VisualTarget::Lease source_recording{};
    bool source_pixels_sample_invariant{};
    bool can_present_source() const noexcept {
        return source_pixels_current && (!scene || fixed_sample_ns || source_pixels_sample_invariant);
    }
};

} // namespace ps2::renderer::gpu
