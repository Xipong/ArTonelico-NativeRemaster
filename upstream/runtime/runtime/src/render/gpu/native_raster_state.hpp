#pragma once

#include <array>
#include <cstdint>

namespace ps2::renderer::gpu::hw {

// Only the first 25 shader words come from the source material. Native
// charts and per-primitive parameters are appended by the drawing owner.
inline constexpr unsigned kSceneRasterWords = 25;
// Native surface layout metadata, not a guest PSM. CT16/16S materials
// continue to classify and execute with their original PSM.
inline constexpr unsigned kNativeFullRgb = 0x100u;

// The GPU setup is the source program followed immediately by the draw's
// sampling chart, depth, composition and optional replacement descriptor.
// screen_setup.glsl uses this same stride for indexed screen draws.
namespace raster_word {
enum : unsigned {
    source_flags=kSceneRasterWords, chart,
    depth=chart+6, sloped_depth, projection, attachment, mip_policy,
    replacement, count=replacement+7,
    uniform_mode=replacement, uniform_texel=uniform_mode+1
};
static_assert(count==44);
}

// The raster classifier and GLSL use the same fixed word layout. Keep
// its named fields at the CPU boundary and the upload layout contiguous.
struct SceneRasterState {
    enum Word : unsigned {
        draw_flags = 0, full_rgb_target = 1, target_width = 2, color_psm = 3, color_write_mask = 4,
        depth_psm = 6, test_blend_sample_modes = 7, alpha_reference = 8,
        blend_fixed_alpha = 9, scissor_x = 10, scissor_y = 11,
        texture_psm = 14, texture_log2_extent = 15, palette_offset = 16,
        palette_flags = 17, wrap_x = 18, wrap_y = 19, texture_alpha = 20,
        fog_rgb = 21, maximum_depth = 23, texture_color_mask = 24
    };
    static constexpr unsigned texturing = 2u;
    std::array<std::uint32_t,kSceneRasterWords> words{};
    std::uint32_t *data() { return words.data(); }
    const std::uint32_t *data() const { return words.data(); }
    std::uint32_t &operator[](Word field) { return words[field]; }
    std::uint32_t operator[](Word field) const { return words[field]; }
    bool textured() const { return (words[draw_flags] & texturing) != 0; }
};
static_assert(sizeof(SceneRasterState) == kSceneRasterWords * sizeof(std::uint32_t));

} // namespace ps2::renderer::gpu::hw
