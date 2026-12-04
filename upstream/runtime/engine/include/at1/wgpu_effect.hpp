#pragma once

#include "at1/scene_renderer.hpp"

namespace at1::wgpu_scene {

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
        bool writes_scene_depth() const noexcept { return writes_scene_depth_; }
        bool supports_paired_depth() const noexcept { return supports_paired_depth_; }
        bool shares_scene_pass() const noexcept { return supports_paired_depth_ && main_scene_load_only_; }
        std::uint64_t source_owner() const noexcept { return source_owner_; }
        std::uint64_t source_lifetime() const noexcept { return source_lifetime_; }
        Recording(const Recording &) = delete;
        Recording &operator=(const Recording &) = delete;
    private:
        friend class EffectRenderer;
        Recording() = default;
        std::weak_ptr<const void> owner_;
        At1HalBuffer vertices_{};
        std::uint64_t vertex_offset_{};
        std::uint32_t vertex_count_{};
        bool writes_scene_depth_{};
        bool supports_paired_depth_{},main_scene_load_only_{};
        std::uint64_t source_owner_{},source_lifetime_{};
        EffectTarget scene_{};
        At1HalBindGroup scene_sample_{}; // borrowed from the recording's retained draw bindings
        std::vector<EffectPlan::Sprite> sprites_;
        std::vector<std::uint32_t> sprite_order_; // identity lookup only; draw order stays authored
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
    bool init(At1HalDevice device, At1HalDevice queue, NearDepth depth,
              Interpolation interpolation = Interpolation::disabled);
    void reset();
    std::unique_ptr<Recording> prepare(const effect_author::Group &source, EffectTarget scene,
        hse_source::Opacity opacity, hse_geometry::Trig trig = {});
    // An open scene pass has this recording's main RGBA, exact and float
    // attachments. Load-only recordings can join without owning its end.
    bool record(At1HalEncoder,const Recording &,At1HalTextureView exact_depth={},At1HalRenderPass scene_pass={}) const;
    // Source and interpolated pictures share immutable mesh/material leases.
    // Sampling writes only changed instance parameters and retargets the main
    // attachment; it never compiles an authored draw stream or uploads vertices.
    bool moves_to(const Recording &,const Recording &) const noexcept;
    // The scene retains both recordings for the lifetime of the transition.
    // These indexes are reused for every temporal sample of that pair.
    class Transition {
    public:
        const Recording *successor() const noexcept { return right_; }
    private:
        friend class EffectRenderer;
        const Recording *left_{},*right_{};
        std::vector<std::pair<std::size_t,std::size_t>> moving_sprites_;
        // The serialized render owner may retry a phase on another target
        // or after canceling an encoder. Keep its immutable parameter leases
        // with this exact pair, separately from the original sprite cache.
        mutable double sampled_alpha_{-1};
        mutable std::vector<std::shared_ptr<const SpriteParameters>> sampled_sprites_;
    };
    Transition match(const Recording &left,const Recording *right) const;
    bool record_sample(At1HalEncoder,const Recording &left,const Transition &,
                       double alpha,EffectTarget output,At1HalTextureView exact_depth={},At1HalRenderPass scene_pass={}) const;
    // One consecutive run at a single ordered consumer position. Callers
    // must end the run before any work not owned by this renderer.
    static constexpr std::size_t max_recordings = 32;
    bool record_batch(At1HalEncoder,std::span<const Recording *const>,At1HalTextureView exact_depth={},
                      At1HalRenderPass scene_pass={}) const;
    bool record(At1HalEncoder encoder, const effect_author::Group &source,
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
        At1HalColor clear;
    };
    std::optional<DirectPlan> prepare_direct(const effect_author::Group &, EffectTarget,
                                             hse_source::Opacity) const;
    const Painter *painter_on(At1HalDevice) const noexcept;
    At1HalBuffer upload_geometry(std::vector<Vertex> &,std::uint64_t &offset) const;
    struct Storage;
    std::shared_ptr<Storage> storage_;
};

} // namespace at1::wgpu_scene
