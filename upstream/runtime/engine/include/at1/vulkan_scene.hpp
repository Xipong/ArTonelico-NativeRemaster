#pragma once

#include "at1/material_pipeline.hpp"
#include "at1/texture_resource_manager.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <at1/vulkan.h>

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
    At1VkBuffer vertices{},buffer{};
    At1VkDescriptorSet group{};
    std::uint32_t offset{};
    ~SpriteParameters();
};

struct Draw {
    At1VkDescriptorSet material{};
    std::uint32_t first{}, count{};
    Paint paint{};
    MaterialPolicy policy{};
    // Supplied by the ordered owner when the coverage paint uses a snapshot.
    // A pass with local_color reads its live attachment directly.
    At1VkDescriptorSet backdrop{};
    std::shared_ptr<const SpriteParameters> sprite{};
    std::uint32_t sprite_index=UINT32_MAX; // provisional plan index, resolved before publication
    std::uint32_t instances{}; // procedural source strips; zero denotes one ordinary instance
};
struct Pass {
    At1VkTexture color{}, depth{};
    At1VkLoadOp load = At1VkLoadOp_Clear;
    At1VkColor clear{0,0,0,1}; // premultiplied, like the attachment contents
    std::array<std::uint32_t,4> scissor{}; // x,y,w,h; only four zeros mean full target
    // A snapshot copies its source color at identical physical coordinates.
    // Sample-only imported targets use the accompanying nearest-sampled draw.
    At1VkTexture snapshot_source{};
    // The following coverage draw has at most one fragment per pixel. Its
    // same-pixel backdrop can be read locally if the output owns that usage.
    bool snapshot_local_candidate{};
    bool local_color{}; // ordered same-pixel reads with no snapshot backing
    constexpr bool valid_scissor() const noexcept {
        const auto [x,y,w,h] = scissor;
        return (w && h) || !(x || y || w || h);
    }
};
struct ScenePass {
    Pass target;
    std::span<const Draw> draws;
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
    bool init(At1VkDevice device, NearDepth depth = NearDepth::small, bool allow_local_color=false);
    void reset();
    At1VkDescriptorSet create_material(At1VkDevice device,At1VkTexture texture,bool linear) const;
    bool encode(At1VkEncoder encoder, const Pass &pass, At1VkBuffer vertices,
                std::uint32_t vertex_count, std::span<const Draw> ordered_draws) const;
    // Compose transient surfaces and their consumers in one command encoder.
    // Malformed draw ranges and missing handles are rejected before recording.
    bool encode_ordered(At1VkEncoder encoder, At1VkBuffer vertices,
                        std::uint32_t vertex_count, std::span<const ScenePass> passes) const;

    const MaterialPipeline &materials() const noexcept { return materials_; }

    static constexpr auto color_format = MaterialPipeline::color_format;
    static constexpr auto depth_format = MaterialPipeline::depth_format;

private:
    friend class EffectRenderer;
    struct Streams {
        At1VkBuffer vertices{};
        std::uint64_t vertex_offset{};
    };
    struct DrawSubstitutions {
        At1VkDescriptorSet source_material{},sampled_material{};
        std::span<const std::shared_ptr<const SpriteParameters>> sprites;
    };
    struct RecordingView {
        Streams streams;
        std::uint32_t vertex_count;
        std::span<const ScenePass> passes;
        At1VkTexture source_color{},source_depth{},output_color{},output_depth{};
        const DrawSubstitutions *substitutions{};
    };
    struct DrawState {
        struct VertexRange {
            At1VkBuffer buffer{};
            std::uint64_t offset{},size{};
            bool operator==(const VertexRange &) const = default;
        };
        VertexRange stream{};
        At1VkRenderPipeline pipeline{};
        At1VkDescriptorSet material{};
        At1VkDescriptorSet backdrop{},sprite{};
        std::uint32_t sprite_offset{};
    };
    bool encode_passes(At1VkEncoder, Streams, std::uint32_t vertex_count,
                       std::span<const ScenePass>) const;
    // An owning Recording may use this only after valid_passes succeeds
    // on its final immutable ranges and draw list.
    bool encode_validated_passes(At1VkEncoder, Streams, std::uint32_t vertex_count,
                                 std::span<const ScenePass>) const;
    // Only EffectRenderer can certify ordered work with owned immutable images
    // and explicit reads of its temporary attachments.
    bool encode_recordings(At1VkEncoder,std::span<const RecordingView>,At1VkTexture scene_depth,
                           At1VkTexture exact_depth,At1VkRenderPass scene_pass) const;
    bool valid_passes(Streams, std::uint32_t vertex_count, std::span<const ScenePass>) const;
    At1VkRenderPass begin_pass(At1VkEncoder,const Pass &,At1VkTexture exact_depth={},bool local_color=false) const;
    void record_draws(At1VkRenderPass, Streams, std::uint64_t vertex_bytes,
                      std::span<const Draw>,DrawState &,bool paired_depth=false,
                      const DrawSubstitutions *substitutions=nullptr,At1VkDescriptorSet local_input={}) const;
    MaterialPipeline materials_;
};

} // namespace at1::vulkan_scene
