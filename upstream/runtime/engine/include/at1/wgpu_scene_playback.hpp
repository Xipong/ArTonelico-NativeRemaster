#pragma once

#include "at1/scene_motion.hpp"
#include "at1/wgpu_effect.hpp"
#include <array>
#include <memory>
#include <vector>

namespace at1::wgpu_scene {

// Generation identifies a logical target, not a rotating swapchain image.
// The render owner changes it on target replacement, even at equal extent.
struct PoseTarget {
    std::uint64_t generation{};
    std::uint32_t width{}, height{};
    bool operator==(const PoseTarget &) const = default;
};

struct PosePart {
    scene_motion::Draw identity;
    std::shared_ptr<const ImageMaterial> material;
    Paint paint{};
    MaterialPolicy policy{};
};

struct NativePose {
    std::uint64_t tick{}, continuity{};
    std::int64_t time_ns{};
    PoseTarget target;
    std::span<const PosePart> parts;
    std::span<const Vertex> vertices;
};

// IDs are supplied by the author/target owner, not inferred from draw order,
// guest addresses, or current vertex values. Change lifetime on reuse and
// continuity on a cut or when per-vertex correspondence is not proven.
struct AuthoredPart { std::uint64_t part{}, lifetime{}; };
enum class TargetCoverage { incomplete, complete };
struct AuthoredPose {
    std::uint64_t tick{}, continuity{};
    std::int64_t time_ns{};
    PoseTarget target;
    // One entry for each draw pass in author order, excluding the clear.
    std::span<const AuthoredPart> parts;
    TargetCoverage coverage = TargetCoverage::incomplete;
};

// One render owner per native timeline/device. Source time and polling use
// the same monotonic domain. Choose a fixed playout delay (normally one source
// interval); this class never advances simulation or submits/presents work.
class ScenePlayback {
    struct AuthoredState {
        std::weak_ptr<const void> renderer;
        WGPUDevice device;
        std::uint32_t depth_max;
        float x_scale;
        effect_author::ClipTransform clip;
        WGPUColor clear;
        std::vector<std::array<std::uint32_t,4>> clips;
        std::vector<std::uint32_t> topology;
        bool matches(const AuthoredState &) const noexcept;
        std::optional<Pass> pass_for(const EffectRenderer &, EffectTarget, PoseTarget) const;
    };
public:
    class Source {
    public:
        ~Source();
        Source(const Source &) = delete;
        Source &operator=(const Source &) = delete;
        std::uint64_t tick() const noexcept { return tick_; }
        std::uint64_t continuity() const noexcept { return continuity_; }
        std::int64_t time_ns() const noexcept { return time_ns_; }
        PoseTarget target() const noexcept { return target_; }
        // Painter, resources, encoder and attachments must use the same device.
        bool record(const Painter &, WGPUCommandEncoder, PoseTarget, const Pass &) const;
        // Authored tickets replay their own clear/scissor, not borrowed pixels.
        bool record(const EffectRenderer &, WGPUCommandEncoder, PoseTarget, EffectTarget) const;

    private:
        friend class ScenePlayback;
        explicit Source(const NativePose &);
        scene_motion::ScenePose pose() const noexcept;
        bool same_shading(const Source &) const noexcept;

        std::uint64_t tick_, continuity_;
        std::int64_t time_ns_;
        PoseTarget target_;
        // Only the two CPU comparisons survive upload; the interleaved
        // rendering stream is retained by WGPU, not copied on the CPU.
        std::vector<scene_motion::Point> points_;
        std::vector<std::array<float,6>> shading_; // UV + RGBA, exact comparison
        std::vector<scene_motion::Draw> identities_;
        std::vector<std::shared_ptr<const ImageMaterial>> materials_;
        std::vector<Draw> draws_;
        bool needs_backdrop_{}; // NativePose supplies immutable images, not destination snapshots.
        std::optional<AuthoredState> authored_;
        WGPUBuffer buffer_{};
        std::uint64_t vertex_offset_{};
    };
    using SourceTicket = std::shared_ptr<const Source>;

    ScenePlayback(WGPUDevice device, std::int64_t playout_delay_ns);
    ~ScenePlayback();
    ScenePlayback(const ScenePlayback &) = delete;
    ScenePlayback &operator=(const ScenePlayback &) = delete;

    // Source tickets always represent real input ticks, independently of Off,
    // intermediate results, subsequent publications or reset. Neither spans
    // nor mutable upload buffers are held. Refusal leaves playback unchanged.
    [[nodiscard]] SourceTicket publish(const NativePose &);
    // On the render owner, after the full target has been authored: one
    // surface, explicit initial Clear{0}, followed by MeshDraw/ImageQuad on
    // that surface with their ordered scissors. 'complete' certifies
    // no omitted color/depth work (including legacy or feedback). HUD/text
    // may be composed later on a separate presentation layer. An unsupported
    // tick cuts playback; if a tick cannot be offered here, call reset().
    // Use the same renderer generation and reuse the immutable source images
    // with stable, nonzero Image::generation. False/empty is not an ACK.
    [[nodiscard]] SourceTicket publish_authored(const EffectRenderer &, const AuthoredPose &,
        const effect_author::Group &, EffectTarget, hse_source::Opacity);
    bool configure(int hz) noexcept { return cadence_.configure(hz); }
    // Issue at cuts, loads, lost continuity, or before rewinding the timeline.
    // Retained tickets still own their data, but are not made current again.
    void reset() noexcept;

    // Records a fresh geometry pass for a strict interior deadline only, with
    // a Painter initialized for interpolation. The two source buffers are
    // bound directly; there is no intermediate geometry upload. False does
    // not select/present a source or acknowledge a game tick. A separate
    // owner chooses whether to record a source, repeat, or skip.
    [[nodiscard]] bool record_intermediate(std::int64_t now_ns, const Painter &,
                                           WGPUCommandEncoder, PoseTarget, const Pass &);
    // The matching renderer must be initialized with Interpolation::enabled.
    // Record to a compatible same-generation attachment separate from any
    // pending source encoding; the render owner submits and presents.
    [[nodiscard]] bool record_intermediate(std::int64_t now_ns, const EffectRenderer &,
                                           WGPUCommandEncoder, PoseTarget, EffectTarget);

private:
    friend class MotionPresenter;
    SourceTicket publish_authored(const EffectRenderer &, const AuthoredPose &,
        const effect_author::Group &, EffectTarget, hse_source::Opacity, bool measured);
    bool record_authored_sample(const EffectRenderer &, WGPUCommandEncoder, PoseTarget, EffectTarget,
                                scene_motion::Sample) const;
    SourceTicket publish(const NativePose &, std::optional<AuthoredState>, bool measured = false,
                         const EffectRenderer *renderer = nullptr,std::vector<Vertex> *owned_vertices = nullptr);
    bool record_pair(std::int64_t now_ns, const Painter &, WGPUCommandEncoder, PoseTarget, const Pass &);
    bool record_sample(scene_motion::Sample, const Painter &, WGPUCommandEncoder, PoseTarget, const Pass &) const;
    WGPUDevice device_{};
    std::int64_t delay_ns_;
    std::uint64_t max_buffer_size_{};
    std::uint32_t max_extent_{};
    SourceTicket previous_, current_;
    std::optional<scene_motion::Pair> pair_;
    scene_motion::Cadence cadence_;
};


} // namespace at1::wgpu_scene
