#pragma once

#include "at1/effect_author.hpp"
#include "at1/wgpu_hse.hpp"

namespace at1::wgpu_scene {

// All views/materials remain owned by the session or the scene generation.
// The main scene (index 0) is already populated; effect surfaces must be
// explicitly cleared by their author before the first draw or sample.
struct EffectTarget {
    WGPUTextureView color{}, depth{};
    WGPUBindGroup sampled{};
    std::uint32_t width{}, height{};
    std::uint32_t depth_max{};
    // Horizontal camera aperture. A wider view keeps the original pixel
    // aspect and vertical framing; the original design interval is centered.
    float x_scale{1};
    WGPUBindGroup repeated{};
    WGPUBindGroup sampled_linear{},repeated_linear{};
};
struct EffectImage {
    std::uint16_t ordinal{};
    WGPUBindGroup sampled{};
};
// One reusable snapshot attachment per destination needing programmable
// composition. The renderer owns the views and both sampling bindings.
// Every use records a fresh copy covering its consuming quad and scissor.
// Such a destination color view must support TextureBinding as well as
// RenderAttachment, like the live native scene and transient surfaces.
struct EffectSnapshot {
    WGPUTextureView color{}, depth{};
    WGPUBindGroup sampled{}, original{};
};
struct EffectPlan {
    struct Batch {
        Pass target;
        std::vector<Draw> draws;
        bool samples_surface{};
    };
    std::vector<Vertex> vertices;
    std::vector<Batch> batches;

    // Call before publishing the output. The caller supplies a uniquely
    // owned vertex upload range/buffer and the ordered scene encoder.
    bool record(const Painter &painter, WGPUCommandEncoder encoder, WGPUBuffer buffer) const;
};

// Validation is side-effect free. Missing/malformed images, unsupported
// effective materials and unowned surface reads reject the transaction. No
// generated path may retire original work based on this preparation alone.
std::optional<EffectPlan> compile_effect(const effect_author::Group &source,
    std::span<const EffectTarget> targets, std::span<const EffectImage> images,
    hse_geometry::Trig trig = {}, std::span<const EffectSnapshot> snapshots = {});

// Render-owner resource cache. Paint policy comes from the scene's materials,
// not a battle name or scene number. Reused attachments are cleared in queue
// order; the caller submits commands in the order it recorded them.
class EffectRenderer {
public:
    // Prepared work owns the vertex/material/attachment handles until the
    // ordered consumer records it. Resize or device reset must not silently
    // reroute it to a different render target.
    class Recording {
    public:
        ~Recording();
        Recording(const Recording &) = delete;
        Recording &operator=(const Recording &) = delete;
    private:
        friend class EffectRenderer;
        Recording() = default;
        std::weak_ptr<const void> owner_;
        WGPUBuffer vertices_{};
        std::uint64_t vertex_offset_{};
        std::uint32_t vertex_count_{};
        std::vector<EffectPlan::Batch> batches_;
        std::vector<ScenePass> passes_;
    };
    EffectRenderer();
    ~EffectRenderer();
    EffectRenderer(const EffectRenderer &) = delete;
    EffectRenderer &operator=(const EffectRenderer &) = delete;
    // Initialize at device startup, before any authored group arrives. The
    // same device/queue/depth/interpolation preserves resources and recordings;
    // reset or a successful change starts a new generation. The caller keeps
    // the device and queue alive until reset or replacement.
    bool init(WGPUDevice device, WGPUQueue queue, NearDepth depth,
              Interpolation interpolation = Interpolation::disabled);
    void reset();
    std::unique_ptr<Recording> prepare(const effect_author::Group &source, EffectTarget scene,
        hse_source::Opacity opacity, hse_geometry::Trig trig = {});
    bool record(WGPUCommandEncoder encoder, const Recording &recording) const;
    // One consecutive run at a single ordered consumer position. Callers
    // must end the run before any work not owned by this renderer.
    static constexpr std::size_t max_recordings = 32;
    bool record_batch(WGPUCommandEncoder, std::span<const Recording *const>) const;
    bool record(WGPUCommandEncoder encoder, const effect_author::Group &source,
                EffectTarget scene, hse_source::Opacity opacity, hse_geometry::Trig trig = {});

private:
    friend class ScenePlayback;
    struct DirectPart {
        std::shared_ptr<const ImageMaterial> material;
        std::uint64_t version;
        Draw draw;
        std::size_t author_index;
    };
    struct DirectPlan {
        std::vector<Vertex> vertices;
        std::vector<DirectPart> parts;
        std::vector<std::array<std::uint32_t,4>> clips;
        WGPUColor clear;
    };
    std::optional<DirectPlan> prepare_direct(const effect_author::Group &, EffectTarget,
                                             hse_source::Opacity) const;
    const Painter *painter_on(WGPUDevice) const noexcept;
    struct Storage;
    std::shared_ptr<Storage> storage_;
};

} // namespace at1::wgpu_scene
