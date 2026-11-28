#pragma once

#include "at1/material_pipeline.hpp"
#include "at1/texture_resource_manager.hpp"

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
    WGPUBuffer vertices{},buffer{};
    WGPUBindGroup group{};
    std::uint32_t offset{};
    ~SpriteParameters();
};

struct Draw {
    WGPUBindGroup material{};
    std::uint32_t first{}, count{};
    Paint paint{};
    MaterialPolicy policy{};
    // Required only for coverage paints. This is an immutable
    // snapshot of this draw's destination, supplied by the ordered owner.
    WGPUBindGroup backdrop{};
    std::shared_ptr<const SpriteParameters> sprite{};
    std::uint32_t sprite_index=UINT32_MAX; // provisional plan index, resolved before publication
    std::uint32_t instances{}; // procedural source strips; zero denotes one ordinary instance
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
    WGPUBindGroup create_material(WGPUDevice device,WGPUTextureView texture,bool linear) const;
    bool encode(WGPUCommandEncoder encoder, const Pass &pass, WGPUBuffer vertices,
                std::uint32_t vertex_count, std::span<const Draw> ordered_draws) const;
    // Compose transient surfaces and their consumers in one command encoder.
    // Malformed draw ranges and missing handles are rejected before recording.
    bool encode_ordered(WGPUCommandEncoder encoder, WGPUBuffer vertices,
                        std::uint32_t vertex_count, std::span<const ScenePass> passes) const;

    const MaterialPipeline &materials() const noexcept { return materials_; }

    static constexpr auto color_format = MaterialPipeline::color_format;
    static constexpr auto depth_format = MaterialPipeline::depth_format;

private:
    friend class EffectRenderer;
    friend class ScenePlayback;
    struct Streams {
        WGPUBuffer vertices{}, previous{}; // current supplies XYZ and all shading attributes
        std::uint32_t fraction_bits{};
        std::uint64_t vertex_offset{}, previous_offset{}; // two immutable ranges
    };
    struct RecordingView {
        Streams streams;
        std::uint32_t vertex_count;
        std::span<const ScenePass> passes;
    };
    struct DrawState {
        struct VertexRange {
            WGPUBuffer buffer{};
            std::uint64_t offset{},size{};
            bool operator==(const VertexRange &) const = default;
        };
        std::array<VertexRange,2> streams{};
        WGPURenderPipeline pipeline{};
        WGPUBindGroup material{};
        WGPUBindGroup backdrop{},sprite{};
        std::uint32_t sprite_offset{};
    };
    bool supports_interpolation() const noexcept { return materials_.supports_interpolation(); }
    using Clip = std::array<std::uint32_t,4>;
    // ScenePlayback has already validated the owned source streams and the
    // exact output pass. Unlike encode_clipped, this is not a general encoder.
    bool encode_interpolated(WGPUCommandEncoder, const Pass &, Streams,
                             std::uint32_t vertex_count, double fraction, std::span<const Draw>,
                             std::span<const Clip>) const;
    bool encode_clipped(WGPUCommandEncoder, const Pass &, Streams, std::uint32_t vertex_count,
                        std::span<const Draw>, std::span<const Clip>) const;
    bool encode_passes(WGPUCommandEncoder, Streams, std::uint32_t vertex_count,
                       std::span<const ScenePass>) const;
    // An owning Recording may use this only after valid_passes succeeds
    // on its final immutable ranges and draw list.
    bool encode_validated_passes(WGPUCommandEncoder, Streams, std::uint32_t vertex_count,
                                 std::span<const ScenePass>) const;
    // Only EffectRenderer can certify ordered work with owned immutable images
    // and explicit reads of its temporary attachments.
    bool encode_recordings(WGPUCommandEncoder, std::span<const RecordingView>) const;
    bool valid_passes(Streams, std::uint32_t vertex_count, std::span<const ScenePass>) const;
    WGPURenderPassEncoder begin_pass(WGPUCommandEncoder, const Pass &) const;
    void record_draws(WGPURenderPassEncoder, Streams, std::uint64_t vertex_bytes,
                      std::span<const Draw>, DrawState &, std::span<const Clip> = {}) const;
    MaterialPipeline materials_;
};

} // namespace at1::wgpu_scene
