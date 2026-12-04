#pragma once

#include "at1/material_pipeline.hpp"
#include "at1/texture_resource_manager.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <at1/hal.h>

namespace at1::vulkan_scene {

// Homogeneous Vulkan clip positions, interleaved in an immutable buffer.
// 2D callers keep w=1; meshes keep the original W for clipping and perspective
// interpolation instead of dividing their UV or position before the rasterizer.
struct Vertex {
    float x, y, z;
    float u, v;
    float r, g, b, a;
    float w = 1.f;
};

// Immutable unit-quad parameters. Source arithmetic is evaluated in the
// vertex shader; unchanged instances retain this exact GPU allocation.
struct SpriteState {
    std::array<float,4> x{},y{},uv{},tint{},chart{},params{};
    std::array<std::int32_t,4> axis{};
    std::array<std::array<float,4>,4> model{},view{},projection{};
    std::array<float,4> wave{},box{};
    std::array<std::array<float,4>,4> clip{}; // composed only on a dirty pose, never per vertex
    bool operator==(const SpriteState &) const=default;
};
struct SpriteParameters {
    At1HalBuffer vertices{},buffer{};
    At1HalDescriptorSet group{};
    std::uint32_t offset{};
    ~SpriteParameters();
};

struct Draw {
    At1HalDescriptorSet material{};
    std::uint32_t first{}, count{};
    Paint paint{};
    MaterialPolicy policy{};
    // Required only for coverage paints. This is an immutable
    // snapshot of this draw's destination, supplied by the ordered owner.
    At1HalDescriptorSet backdrop{};
    std::shared_ptr<const SpriteParameters> sprite{};
    std::uint32_t sprite_index=UINT32_MAX; // provisional plan index, resolved before publication
    std::uint32_t instances{}; // procedural source strips; zero denotes one ordinary instance
};
struct Pass {
    At1HalTextureView color{}, depth{};
    At1HalLoadOp load = At1HalLoadOp_Clear;
    At1HalColor clear{0,0,0,1}; // premultiplied, like the attachment contents
    std::array<std::uint32_t,4> scissor{}; // x,y,w,h; only four zeros mean full target
    constexpr bool valid_scissor() const noexcept {
        const auto [x,y,w,h] = scissor;
        return (w && h) || !(x || y || w || h);
    }
};
struct ScenePass {
    Pass target;
    std::span<const Draw> draws;
    // Produced attachments consumed by this phase; immutable image inputs
    // already enter command recording in their published read state.
    std::span<const At1HalTextureView> sampled_views{};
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
    bool init(At1HalDevice device, NearDepth depth = NearDepth::small,
              Interpolation interpolation = Interpolation::disabled);
    void reset();
    At1HalDescriptorSet create_material(At1HalDevice device,At1HalTextureView texture,bool linear) const;
    bool encode(At1HalEncoder encoder, const Pass &pass, At1HalBuffer vertices,
                std::uint32_t vertex_count, std::span<const Draw> ordered_draws) const;
    // Compose transient surfaces and their consumers in one command encoder.
    // Malformed draw ranges and missing handles are rejected before recording.
    bool encode_ordered(At1HalEncoder encoder, At1HalBuffer vertices,
                        std::uint32_t vertex_count, std::span<const ScenePass> passes) const;

    const MaterialPipeline &materials() const noexcept { return materials_; }

    static constexpr auto color_format = MaterialPipeline::color_format;
    static constexpr auto depth_format = MaterialPipeline::depth_format;

private:
    friend class EffectRenderer;
    friend class ScenePlayback;
    struct Streams {
        At1HalBuffer vertices{}, previous{}; // current supplies XYZ and all shading attributes
        std::uint32_t fraction_bits{};
        std::uint64_t vertex_offset{}, previous_offset{}; // two immutable ranges
    };
    struct DrawSubstitutions {
        At1HalDescriptorSet source_material{},sampled_material{};
        std::span<const std::shared_ptr<const SpriteParameters>> sprites;
    };
    struct RecordingView {
        Streams streams;
        std::uint32_t vertex_count;
        std::span<const ScenePass> passes;
        At1HalTextureView source_color{},source_depth{},output_color{},output_depth{};
        const DrawSubstitutions *substitutions{};
    };
    struct DrawState {
        struct VertexRange {
            At1HalBuffer buffer{};
            std::uint64_t offset{},size{};
            bool operator==(const VertexRange &) const = default;
        };
        std::array<VertexRange,2> streams{};
        At1HalRenderPipeline pipeline{};
        At1HalDescriptorSet material{};
        At1HalDescriptorSet backdrop{},sprite{};
        std::uint32_t sprite_offset{};
    };
    bool supports_interpolation() const noexcept { return materials_.supports_interpolation(); }
    using Clip = std::array<std::uint32_t,4>;
    // ScenePlayback has already validated the owned source streams and the
    // exact output pass. Unlike encode_clipped, this is not a general encoder.
    bool encode_interpolated(At1HalEncoder, const Pass &, Streams,
                             std::uint32_t vertex_count, double fraction, std::span<const Draw>,
                             std::span<const Clip>) const;
    bool encode_clipped(At1HalEncoder, const Pass &, Streams, std::uint32_t vertex_count,
                        std::span<const Draw>, std::span<const Clip>) const;
    bool encode_passes(At1HalEncoder, Streams, std::uint32_t vertex_count,
                       std::span<const ScenePass>) const;
    // An owning Recording may use this only after valid_passes succeeds
    // on its final immutable ranges and draw list.
    bool encode_validated_passes(At1HalEncoder, Streams, std::uint32_t vertex_count,
                                 std::span<const ScenePass>) const;
    // Only EffectRenderer can certify ordered work with owned immutable images
    // and explicit reads of its temporary attachments.
    bool encode_recordings(At1HalEncoder,std::span<const RecordingView>,At1HalTextureView scene_depth,
                           At1HalTextureView exact_depth,At1HalRenderPass scene_pass) const;
    bool valid_passes(Streams, std::uint32_t vertex_count, std::span<const ScenePass>) const;
    At1HalRenderPass begin_pass(At1HalEncoder,const Pass &,At1HalTextureView exact_depth={}) const;
    void record_draws(At1HalRenderPass, Streams, std::uint64_t vertex_bytes,
                      std::span<const Draw>,DrawState &,std::span<const Clip> = {},bool paired_depth=false,
                      const DrawSubstitutions *substitutions=nullptr) const;
    MaterialPipeline materials_;
};

} // namespace at1::vulkan_scene
