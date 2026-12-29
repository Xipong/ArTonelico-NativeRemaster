#pragma once

#include "ps2/camera_projection.hpp"
#include <atomic>

namespace at1::camera {
using ps2::camera_projection::AspectRatio;
using ps2::camera_projection::classic_aspect;
using ps2::camera_projection::wide_aspect;
using ps2::camera_projection::classic_x_scale;
using ps2::camera_projection::wide_x_scale;
using ps2::camera_projection::drawable_aspect;
using ps2::camera_projection::x_scale;
using ps2::camera_projection::project_x;
using ps2::camera_projection::unproject_x;

// Window changes are requests. The source owner latches one ratio at the
// boundary and sends that same value to the render owner in command order.
namespace detail {
inline std::atomic<std::uint64_t> requested{(std::uint64_t(wide_aspect.width) << 32) | wide_aspect.height};
inline std::atomic<float> source_x_scale{wide_x_scale};
}
inline void request_aspect(AspectRatio ratio) noexcept {
    detail::requested.store((std::uint64_t(ratio.width) << 32) | std::uint32_t(ratio.height), std::memory_order_release);
}
inline AspectRatio requested_aspect() noexcept {
    const auto packed = detail::requested.load(std::memory_order_acquire);
    return {int(packed >> 32), int(std::uint32_t(packed))};
}
inline void publish_x_scale(float scale) noexcept { detail::source_x_scale.store(scale, std::memory_order_release); }
inline float active_x_scale() noexcept { return detail::source_x_scale.load(std::memory_order_acquire); }
inline AspectRatio latch_aspect() noexcept {
    const auto ratio = requested_aspect();
    publish_x_scale(x_scale(ratio));
    return ratio;
}
}
