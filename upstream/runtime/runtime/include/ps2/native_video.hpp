#pragma once
#include "at1_camera_projection.hpp"
#include "ps2/video_geometry.hpp"

namespace ps2::native_video {
using Initial = WindowMode<720>;

constexpr Rect fit(int width, int height, at1::camera::AspectRatio aspect) {
    return fit(width, height, aspect.width, aspect.height);
}

// Native source dimensions until the display owner publishes its viewport.
constexpr std::uint32_t kAt1RasterWidth = 640, kAt1RasterHeight = 448;
} // namespace ps2::native_video
