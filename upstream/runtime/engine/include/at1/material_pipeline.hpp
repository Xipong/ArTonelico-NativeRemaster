#pragma once

#include "at1/effect_author.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <at1/vulkan.h>

namespace at1::vulkan_scene {

enum class Paint : unsigned { solid, source_over, additive, modulated_add_rgb, subtractive_rgb,
    coverage_source_over_rgb, source_over_replace_alpha, nonzero_source_over_rgb,
    surface_source_over, surface_additive, count };
constexpr bool samples_straight(Paint paint) noexcept {
    return paint==Paint::modulated_add_rgb || paint==Paint::subtractive_rgb;
}
constexpr bool reads_backdrop(Paint paint) noexcept {
    return paint==Paint::coverage_source_over_rgb || paint==Paint::nonzero_source_over_rgb;
}
constexpr bool samples_surface(Paint paint) noexcept {
    return reads_backdrop(paint) || paint==Paint::surface_source_over || paint==Paint::surface_additive;
}
enum class NearDepth { small, large };
// Values shared with the Painter's fragment shader.
enum class AlphaCompare : std::uint8_t {
    always=0, never=1, less=2, less_equal=3, equal=4, greater_equal=5, greater=6, not_equal=7,
};
struct AlphaTest {
    AlphaCompare compare = AlphaCompare::always;
    // Compare round-to-nearest UNORM8 shaded alpha (sampled alpha * tint alpha).
    // A failed comparison writes neither color nor depth.
    std::uint8_t reference{};
    bool operator==(const AlphaTest &) const = default;
};
enum class DepthWrite : std::uint8_t { paint_default, disabled, enabled };
struct MaterialPolicy {
    AlphaTest alpha{};
    // Does not change the depth comparison or the blend equation. The default
    // writes depth for solid draws only, preserving the original Painter behavior.
    DepthWrite depth_write = DepthWrite::paint_default;
    // Strength of the RGB-only blend on straight color, in 1/256 units.
    // 256 is neutral. It does not change alpha or the destination write mask.
    std::uint16_t rgb_weight = 256;
    constexpr bool writes_depth(Paint paint) const noexcept {
        return depth_write==DepthWrite::enabled || (depth_write==DepthWrite::paint_default && paint==Paint::solid);
    }
    constexpr bool valid() const noexcept {
        return alpha.compare <= AlphaCompare::not_equal && depth_write <= DepthWrite::enabled && rgb_weight<=256;
    }
    bool operator==(const MaterialPolicy &) const = default;
};
struct ResolvedMaterial {
    Paint paint;
    MaterialPolicy policy;
};

// Native authors describe a material, not a shader key. This owner is the
// only translation from that contract to GPU alpha/depth/blend policy.
std::optional<ResolvedMaterial> resolve_material(const effect_author::Material &) noexcept;

// Owns all material GPU state for one renderer generation. Geometry consumers
// borrow a pipeline and binding; they do not choose blend equations, depth
// writes, alpha packing, sampler state or shader entry points themselves.
class MaterialPipeline {
public:
    MaterialPipeline() = default;
    ~MaterialPipeline();
    MaterialPipeline(const MaterialPipeline &) = delete;
    MaterialPipeline &operator=(const MaterialPipeline &) = delete;
    bool init(At1VkDevice, NearDepth, bool allow_local_color=false);
    void reset();
    bool ready() const noexcept { return materials_ != nullptr; }
    At1VkDescriptorSet create_material(At1VkDevice, At1VkTexture, bool linear) const;
    At1VkRenderPipeline select(Paint, const MaterialPolicy &, bool sprite=false,bool paired_depth=false,
                               bool local_color=false) const noexcept;
    bool supports_local_color() const noexcept { return local_color_!=nullptr; }
    At1VkDescriptorSet bind_local_color(At1VkTexture) const;
    At1VkDescriptorSet create_sprite(At1VkBuffer) const;
    double clear_depth() const noexcept { return depth_ == NearDepth::large ? 0.0 : 1.0; }
    static constexpr std::uint32_t packed_policy(const MaterialPolicy &policy) noexcept {
        return (std::uint32_t(policy.rgb_weight) << 11u) |
            (std::uint32_t(policy.alpha.compare) << 8u) | policy.alpha.reference;
    }
    static constexpr auto color_format = At1VkTextureFormat_RGBA8Unorm;
    static constexpr auto depth_format = At1VkTextureFormat_Depth32Float;

private:
    // Ordinary paints occupy their enum slots. Three attachment variants
    // have a distinct shader interface and the same two depth-write policies.
    static constexpr unsigned local_coverage=static_cast<unsigned>(Paint::count);
    static constexpr unsigned local_nonzero=local_coverage+1;
    static constexpr unsigned paired_source_over=local_nonzero+1;
    using Pipelines = std::array<std::array<At1VkRenderPipeline,2>,paired_source_over+1>;
    At1VkDescriptorSetLayout materials_{},sprites_{},local_color_{};
    At1VkDevice device_{};
    NearDepth depth_ = NearDepth::small;
    std::array<At1VkSampler,2> samplers_{};
    std::array<Pipelines,2> pipelines_{}; // mesh, procedural sprite
};

} // namespace at1::vulkan_scene
