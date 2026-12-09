#pragma once

#include "at1/scene_renderer.hpp"
#include "at1/effect_visual_state.hpp"
#include <map>

namespace at1::vulkan_scene {

// Render-owner resource cache. Paint policy comes from the scene's materials,
// not a battle name or scene number. Reused attachments are cleared in queue
// order; the caller submits commands in the order it recorded them.
class EffectRenderer {
    struct SpriteKey {
        std::uint64_t owner{},lifetime{};
        std::uint32_t author{};
        std::uint64_t part{},incarnation{};
        auto operator<=>(const SpriteKey &) const = default;
    };
    struct Resources;
    struct ResourceEvent {
        std::int64_t time_ns;
        std::shared_ptr<const Resources> value;
    };
    using EventHistory=std::vector<ResourceEvent>;
    using ChannelHistory=std::shared_ptr<const EffectVisualState>;
public:
    // Prepared work owns the vertex/material/attachment handles until the
    // ordered consumer records it. Resize or device reset must not silently
    // reroute it to a different render target.
    class Recording {
    public:
        ~Recording();
        std::shared_ptr<const effect_author::Group> authored_group() const noexcept;
        bool writes_scene_depth() const noexcept { return writes_scene_depth_; }
        bool supports_paired_depth() const noexcept { return supports_paired_depth_; }
        bool shares_scene_pass() const noexcept { return supports_paired_depth_ && main_scene_load_only_; }
        std::uint64_t source_owner() const noexcept { return source_owner_; }
        std::uint64_t source_lifetime() const noexcept { return source_lifetime_; }
        std::uint64_t content_key() const noexcept { return sampled_content_key_; }
        bool scene_local_at(std::int64_t time_ns) const noexcept;
        bool same_scene_sample(std::int64_t time_ns,const Recording &old,std::int64_t old_time_ns) const noexcept;
        Recording(const Recording &) = delete;
        Recording &operator=(const Recording &) = delete;
    private:
        friend class EffectRenderer;
        Recording() = default;
        const Resources *resources_at(std::int64_t time_ns) const noexcept;
        std::shared_ptr<const Resources> source_;
        std::shared_ptr<const EventHistory> events_;
        bool writes_scene_depth_{};
        bool supports_paired_depth_{},main_scene_load_only_{};
        std::uint64_t source_owner_{},source_lifetime_{};
        std::map<SpriteKey,ChannelHistory> visual_states_;
        std::map<const Resources *,std::vector<const EffectVisualState *>> visual_channels_;
        mutable std::int64_t sampled_time_ns_{-1};
        mutable const Resources *sampled_resources_{};
        mutable const Resources *snapshot_fallback_source_{};
        mutable std::shared_ptr<const Resources> snapshot_fallback_;
        mutable std::uint64_t sampled_content_key_{};
        mutable std::vector<std::shared_ptr<const SpriteParameters>> sampled_sprites_;
    };
    EffectRenderer();
    ~EffectRenderer();
    EffectRenderer(const EffectRenderer &) = delete;
    EffectRenderer &operator=(const EffectRenderer &) = delete;
    // Initialize at device startup, before any authored group arrives. The
    // same device/depth preserves resources and recordings;
    // reset or a successful change starts a new generation. The caller keeps
    // the device alive until reset or replacement.
    bool init(At1VkDevice device, NearDepth depth);
    void reset();
    std::unique_ptr<Recording> prepare(const effect_author::Group &source, EffectTarget scene,
        hse_source::Opacity opacity, hse_geometry::Trig trig = {});
    std::unique_ptr<Recording> prepare_owned(std::shared_ptr<const effect_author::Group> source,
        EffectTarget scene,hse_source::Opacity opacity,hse_geometry::Trig trig = {});
    // Publish numeric keys and resource events only after the ordered tape
    // owns the fully prepared recording. A rejected or throwing consumer must
    // not retain it. The consumer must not reenter this renderer.
    using TakeRecording=bool (*)(void *,std::shared_ptr<const Recording>);
    bool admit_owned(std::shared_ptr<const effect_author::Group> source,EffectTarget scene,
        hse_source::Opacity opacity,hse_geometry::Trig trig,TakeRecording take,void *context);
    // An open scene pass has this recording's main RGBA, exact and float
    // attachments. Load-only recordings can join without owning its end.
    bool record(At1VkEncoder,const Recording &,At1VkTexture exact_depth={},At1VkRenderPass scene_pass={}) const;
    // Evaluate the authored sprite owners at the same game time as the
    // world and camera. Meshes/materials stay resident across display frames.
    bool record_at(At1VkEncoder,const Recording &,std::int64_t game_time_ns,
                   EffectTarget output,At1VkTexture exact_depth={},At1VkRenderPass scene_pass={},
                   const char **failure=nullptr) const;
    // One consecutive run at a single ordered consumer position. Callers
    // must end the run before any work not owned by this renderer.
    static constexpr std::size_t max_recordings = 32;
    bool record_batch(At1VkEncoder,std::span<const Recording *const>,At1VkTexture exact_depth={},
                      At1VkRenderPass scene_pass={}) const;
    bool record(At1VkEncoder encoder, const effect_author::Group &source,
                EffectTarget scene, hse_source::Opacity opacity, hse_geometry::Trig trig = {});

private:
    bool prepare_impl(const effect_author::Group &,EffectTarget,hse_source::Opacity,hse_geometry::Trig,
        std::shared_ptr<const effect_author::Group>,std::unique_ptr<Recording> &,TakeRecording=nullptr,void *context=nullptr);
    std::shared_ptr<Resources> prepare_resources(const effect_author::Group &,EffectTarget,
        hse_source::Opacity,hse_geometry::Trig,std::vector<SpriteKey> &identities,
        const Resources *previous,bool retain_source) const;
    At1VkBuffer upload_geometry(std::vector<Vertex> &,std::uint64_t &offset) const;
    struct Storage;
    std::shared_ptr<Storage> storage_;
};

} // namespace at1::vulkan_scene
