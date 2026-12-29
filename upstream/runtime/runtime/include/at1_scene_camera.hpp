#pragma once
#include "at1_scene_source.hpp"
#include "ps2/camera_pose.hpp"

namespace ps2::scene_camera {
// The global HiP context has two pose publishers: the battle look-at
// constructor and the map owner. A matrix-only receipt has no source.
// Decode the sealed identity, never the EE's current map pointer.
inline constexpr unsigned model_context=0xc26870,look_at_source=model_context+400;
inline bool map_model(const Camera &camera) noexcept {
    const auto source=static_cast<std::uint32_t>(camera.identity);
    return camera.identity>>32==model_context && source!=0 && source!=look_at_source;
}
} // namespace ps2::scene_camera
