#ifndef AT1_CAMERA_PROJECTION_HPP
#define AT1_CAMERA_PROJECTION_HPP
// The source chart describes a 4:3 picture independently of its 640x448
// storage lattice. Horizontal expansion keeps the original vertical FOV.
#include <atomic>
#include <cstdint>

namespace at1::camera {
struct AspectRatio {
    int width, height;
    constexpr bool operator==(const AspectRatio &other) const noexcept {
        return std::int64_t(width) * other.height == std::int64_t(other.width) * height;
    }
};
inline constexpr AspectRatio classic_aspect{4, 3}, wide_aspect{16, 9};
inline constexpr float classic_x_scale = 1.0f, wide_x_scale = 0.75f;

constexpr AspectRatio drawable_aspect(int width, int height, bool follow_drawable) noexcept {
    if (!follow_drawable) return classic_aspect;
    if (width <= 0 || height <= 0) return wide_aspect; // no drawable yet
    // A narrow window fits the original aperture instead of cropping it.
    return std::int64_t(width) * classic_aspect.height >= std::int64_t(height) * classic_aspect.width
        ? AspectRatio{width, height} : classic_aspect;
}
constexpr float x_scale(AspectRatio ratio) noexcept {
    return static_cast<float>((double(classic_aspect.width) * ratio.height) /
                              (double(classic_aspect.height) * ratio.width));
}
constexpr double project_x(double x, double logical_w, double scale) noexcept {
    const auto center = logical_w * 0.5;
    return (x - center) * scale + center;
}
constexpr double unproject_x(double x, double logical_w, double scale) noexcept {
    const auto center = logical_w * 0.5;
    return (x - center) / scale + center;
}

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
#endif
