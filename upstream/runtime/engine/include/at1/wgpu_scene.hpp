#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <webgpu/webgpu.h>

namespace at1::wgpu_scene {

// Homogeneous WebGPU clip positions, interleaved in an immutable buffer.
// 2D callers keep w=1; meshes keep the original W for clipping and perspective
// interpolation instead of dividing their UV or position before the rasterizer.
struct Vertex {
    float x, y, z;
    float u, v;
    float r, g, b, a;
    float w = 1.f;
};

enum class Paint : unsigned { solid, source_over, additive, modulated_add_rgb, subtractive_rgb,
    coverage_source_over_rgb, source_over_replace_alpha, nonzero_source_over_rgb,
    surface_source_over, surface_additive, additive_replace_alpha,
    surface_source_over_replace_alpha, surface_additive_replace_alpha,
    ordered_image, ordered_surface, ordered_image_rgb, ordered_surface_rgb,
    ordered_image_alpha128, ordered_surface_alpha128, count };
constexpr bool ordered_composition(Paint paint) noexcept {
    return paint==Paint::ordered_image || paint==Paint::ordered_surface ||
        paint==Paint::ordered_image_rgb || paint==Paint::ordered_surface_rgb ||
        paint==Paint::ordered_image_alpha128 || paint==Paint::ordered_surface_alpha128;
}
constexpr bool surface_composition(Paint paint) noexcept {
    return paint==Paint::surface_source_over || paint==Paint::surface_additive ||
        paint==Paint::surface_source_over_replace_alpha || paint==Paint::surface_additive_replace_alpha;
}
constexpr bool samples_straight(Paint paint) noexcept {
    return paint==Paint::modulated_add_rgb || paint==Paint::subtractive_rgb;
}
constexpr bool reads_backdrop(Paint paint) noexcept {
    return paint==Paint::coverage_source_over_rgb || paint==Paint::nonzero_source_over_rgb || ordered_composition(paint);
}
constexpr bool samples_surface(Paint paint) noexcept {
    return paint==Paint::coverage_source_over_rgb || paint==Paint::nonzero_source_over_rgb ||
        paint==Paint::surface_source_over || paint==Paint::surface_additive ||
        paint==Paint::surface_source_over_replace_alpha || paint==Paint::surface_additive_replace_alpha ||
        paint==Paint::ordered_surface || paint==Paint::ordered_surface_rgb || paint==Paint::ordered_surface_alpha128;
}
enum class NearDepth { small, large };
enum class Interpolation { disabled, enabled };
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
enum class DestinationAlpha : std::uint8_t { always, zero, one };
enum class ColorEncoding : std::uint8_t { rgba8, rgb5a1 };
enum class CompositeBlend : std::uint8_t { source_over, additive, source_over_replace_alpha, additive_replace_alpha };
enum class DepthCompare : std::uint8_t { near_equal, always, never, near };
struct MaterialPolicy {
    AlphaTest alpha{};
    // Does not change the depth comparison or the blend equation. The default
    // writes depth for solid draws only, preserving the original Painter behavior.
    DepthWrite depth_write = DepthWrite::paint_default;
    // Strength of the RGB-only blend on straight color, in 1/256 units.
    // 256 is neutral. It does not change alpha or the destination write mask.
    std::uint16_t rgb_weight = 256;
    DestinationAlpha destination_alpha{};
    ColorEncoding encoding{};
    CompositeBlend composite_blend{};
    bool binary_coverage{};
    bool straight_coverage{};
    bool linear{},repeat{};
    DepthCompare depth_compare{};
    constexpr bool valid() const noexcept {
        return alpha.compare <= AlphaCompare::not_equal && depth_write <= DepthWrite::enabled && rgb_weight<=256 &&
            destination_alpha<=DestinationAlpha::one && encoding<=ColorEncoding::rgb5a1 &&
            composite_blend<=CompositeBlend::additive_replace_alpha && depth_compare<=DepthCompare::near;
    }
    bool operator==(const MaterialPolicy &) const = default;
};
struct Draw {
    WGPUBindGroup material{};
    std::uint32_t first{}, count{};
    Paint paint{};
    MaterialPolicy policy{};
    // Required only for coverage paints. This is an immutable
    // snapshot of this draw's destination, supplied by the ordered owner.
    WGPUBindGroup backdrop{};
};
struct Pass {
    WGPUTextureView color{}, depth{};
    WGPULoadOp load = WGPULoadOp_Clear;
    WGPUColor clear{0,0,0,1}; // premultiplied, like the attachment contents
    std::array<std::uint32_t,4> scissor{}; // x,y,w,h; only four zeros mean full target
    constexpr bool valid_scissor() const noexcept {
        const auto [x,y,w,h] = scissor;
        return (w && h) || !(x || y || w || h);
    }
};
struct ScenePass {
    Pass target;
    std::span<const Draw> draws;
    bool samples_surface{}; // a read of a produced attachment, not an immutable image
};

// The renderer borrows native targets and decoded texture views. Resource
// versions, transition boundaries, depth ordering and pass dependencies are
// supplied by the scene owner, never inferred from a packet or framebuffer.
class Painter {
public:
    ~Painter();
    Painter() = default;
    Painter(const Painter &) = delete;
    Painter &operator=(const Painter &) = delete;
    // Ordinary passes always use the original single-stream pipelines.
    bool init(WGPUDevice device, NearDepth depth = NearDepth::small,
              Interpolation interpolation = Interpolation::disabled);
    void reset();
    WGPUBindGroup create_material(WGPUDevice device,WGPUTextureView texture,bool linear,bool repeat=false) const;
    bool encode(WGPUCommandEncoder encoder, const Pass &pass, WGPUBuffer vertices,
                std::uint32_t vertex_count, std::span<const Draw> ordered_draws) const;
    // Compose transient surfaces and their consumers in one command encoder.
    // Malformed draw ranges and missing handles are rejected before recording.
    bool encode_ordered(WGPUCommandEncoder encoder, WGPUBuffer vertices,
                        std::uint32_t vertex_count, std::span<const ScenePass> passes) const;

    static constexpr auto color_format = WGPUTextureFormat_RGBA8Unorm;
    static constexpr auto depth_format = WGPUTextureFormat_Depth32Float;

private:
    friend class EffectRenderer;
    friend class ScenePlayback;
    struct Streams {
        WGPUBuffer vertices{}, previous{}; // current supplies XYZ and all shading attributes
        std::uint32_t fraction_bits{};
        std::uint64_t vertex_offset{}; // byte offset in the current stream only
    };
    struct RecordingView {
        Streams streams;
        std::uint32_t vertex_count;
        std::span<const ScenePass> passes;
    };
    struct DrawState {
        WGPURenderPipeline pipeline{};
        WGPUBindGroup material{};
        WGPUBindGroup backdrop{};
    };
    using Pipelines = std::array<std::array<WGPURenderPipeline,8>,static_cast<unsigned>(Paint::count)>;
    bool supports_interpolation() const noexcept { return interpolated_[0][0] != nullptr; }
    using Clip = std::array<std::uint32_t,4>;
    bool encode_interpolated(WGPUCommandEncoder, const Pass &, WGPUBuffer previous, WGPUBuffer current,
                             std::uint32_t vertex_count, double fraction, std::span<const Draw>,
                             std::span<const Clip>) const;
    bool encode_clipped(WGPUCommandEncoder, const Pass &, Streams, std::uint32_t vertex_count,
                        std::span<const Draw>, std::span<const Clip>) const;
    bool encode_passes(WGPUCommandEncoder, Streams, std::uint32_t vertex_count,
                       std::span<const ScenePass>) const;
    // Only EffectRenderer can certify ordered work with owned immutable images
    // and explicit reads of its temporary attachments.
    bool encode_recordings(WGPUCommandEncoder, std::span<const RecordingView>) const;
    bool valid_passes(Streams, std::uint32_t vertex_count, std::span<const ScenePass>) const;
    WGPURenderPassEncoder begin_pass(WGPUCommandEncoder, const Pass &) const;
    void record_draws(WGPURenderPassEncoder, Streams, std::uint64_t vertex_bytes,
                      std::span<const Draw>, DrawState &, std::span<const Clip> = {}) const;
    WGPUBindGroupLayout materials_{};
    NearDepth depth_ = NearDepth::small;
    std::array<WGPUSampler,4> samplers_{};
    Pipelines pipelines_{}, interpolated_{};
};

// Owns one decoded, immutable image on the device. Upload takes straight
// RGBA8; the encoding determines what the fragment shader samples.
// Share group() between passes and poses. A new image revision gets a new
// object, never a write to a texture referenced by prior queued work.
class ImageMaterial {
public:
    enum class Encoding { premultiply, preserve_straight, preserve_coverage };
    ImageMaterial() = default;
    ~ImageMaterial();
    ImageMaterial(const ImageMaterial &) = delete;
    ImageMaterial &operator=(const ImageMaterial &) = delete;
    bool upload(const Painter &painter, WGPUDevice device, WGPUQueue queue,
                std::uint32_t width, std::uint32_t height,
                std::span<const std::byte> rgba, bool linear,Encoding encoding=Encoding::premultiply,bool repeat=false);
    WGPUBindGroup group() const noexcept { return group_; }
    bool supports(Paint paint) const noexcept {
        if (encoding_==Encoding::preserve_coverage)
            return group_ && (paint==Paint::ordered_image || paint==Paint::ordered_image_rgb ||
                              paint==Paint::ordered_image_alpha128);
        return group_ && paint<Paint::count && !samples_surface(paint) &&
            (encoding_==Encoding::preserve_straight)==samples_straight(paint);
    }

private:
    WGPUTexture texture_{};
    WGPUBindGroup group_{};
    Encoding encoding_=Encoding::premultiply;
};

} // namespace at1::wgpu_scene
