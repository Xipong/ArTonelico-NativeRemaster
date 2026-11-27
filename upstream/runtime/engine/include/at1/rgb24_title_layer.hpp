#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>

namespace at1::wgpu_scene {

// Authored RGB24 material in the original 1/128 domain. The target owner,
// not this representation, certifies placement and depth/alias ordering.
struct RGB24Coat {
    std::uint32_t rgba{}, alpha{}, test{}, mask{};
    std::uint8_t texture_alpha{128};
    bool alpha_nonzero{}, color_clamp{true}, per_pixel_blend{};
    bool operator==(const RGB24Coat &) const = default;
    bool supported() const noexcept {
        // ZTE=ALWAYS still needs the caller's masked-depth proof.
        return !(test & ~0x7ffffu) && (!(test & (1u<<16)) || (test >> 17) == 1u) &&
               !(alpha & ~0xff0000ffu);
    }
};

// One full, unshifted 640×448 title coat, with original texel UV endpoints
// (0.5,0.5) -> (640.5,448.5). This is source art, never a composited picture.
struct RGB24WholePixels {
    std::shared_ptr<const std::uint32_t> data; // aliases retained source owner
    std::size_t size{};
};
struct RGB24WholeLayer {
    RGB24WholePixels pixels; // immutable, low 24 bits RGB, row-major
    RGB24Coat coat;
    bool linear{};
};

} // namespace at1::wgpu_scene
