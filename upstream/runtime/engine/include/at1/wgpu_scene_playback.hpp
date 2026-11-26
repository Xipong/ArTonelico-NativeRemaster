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
        std::optional<AuthoredState> authored_;
        WGPUBuffer buffer_{};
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
    friend class AuthoredMotion;
    bool record_authored_sample(const EffectRenderer &, WGPUCommandEncoder, PoseTarget, EffectTarget,
                                scene_motion::Sample) const;
    SourceTicket publish(const NativePose &, std::optional<AuthoredState>);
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

// Pin actual color AND depth allocations, not just the working target's
// extent. The bank owner must not write/destroy either texture while leased.
// Construct off the optional presentation path (this creates two views).
class HeldSceneTarget {
public:
    using Lease = std::shared_ptr<const HeldSceneTarget>;
    static Lease retain(PoseTarget, std::uint64_t generation, WGPUTexture color, WGPUTexture depth,
                        std::uint32_t depth_max, float x_scale=1.f);
    ~HeldSceneTarget();
    HeldSceneTarget(const HeldSceneTarget &) = delete;
    HeldSceneTarget &operator=(const HeldSceneTarget &) = delete;
    PoseTarget layout() const noexcept { return layout_; }
    std::uint64_t generation() const noexcept { return generation_; }
    WGPUTexture color() const noexcept { return color_; }
    WGPUTexture depth() const noexcept { return depth_; }
    EffectTarget views() const noexcept { return views_; }
    bool disjoint(const HeldSceneTarget &) const noexcept;

private:
    HeldSceneTarget(PoseTarget, std::uint64_t, WGPUTexture, WGPUTexture, std::uint32_t, float);
    PoseTarget layout_;
    std::uint64_t generation_;
    WGPUTexture color_, depth_;
    EffectTarget views_;
};

// Indexed queue completion from the existing render owner, on a non-reused
// queue/device lifetime. A submitted index or CPU handoff is not a completion.
struct MotionFence {
    std::uint64_t epoch{}, index{};
    bool operator==(const MotionFence &) const = default;
    bool reached_by(MotionFence completed) const noexcept {
        return epoch && index && epoch==completed.epoch && index<=completed.index;
    }
};

struct MotionSource {
    std::uint64_t token{}; // actual picture token, not the draw interval / VBlank
    std::int64_t deadline_ns{};
    MotionFence sealed;
    HeldSceneTarget::Lease target;
    bool operator==(const MotionSource &) const = default;
};

struct MotionSlot {
    // Exact held newer source; the older one must already have succeeded at
    // the native present boundary. All times use the host's monotonic clock.
    const MotionSource *held{};
    MotionFence completed;
    std::uint64_t shown_token{};
    std::int64_t shown_ns{}, now_ns{}, deadline_ns{}, expires_ns{};
    // Positive authority from the render owner. False for any source work or
    // attempt due, capture, menu, transition, or absence of a spare GPU/surface slot.
    bool spare{};
    unsigned ordinal{1}; // owner-assigned interior slot, 1..3 within a source pair
    // Optional recording lead only. It never advances the presentation window.
    std::int64_t lead_ns{};
};

struct MotionRecording {
    std::uint64_t serial{};
    std::uint64_t owner{};
    explicit operator bool() const noexcept { return serial && owner; }
    bool operator==(const MotionRecording &) const = default;
};

// Render-only admission for a completely authored scene. Up to three ordered,
// nonoverlapping interior slots; no submit, surface access, poll, sleep or ACK.
class AuthoredMotion {
public:
    explicit AuthoredMotion(WGPUDevice device);
    void reset() noexcept;
    [[nodiscard]] ScenePlayback::SourceTicket publish(const MotionSource &, const EffectRenderer &,
        const AuthoredPose &, const effect_author::Group &, hse_source::Opacity);

    // Presenter's clock proposes windows on the sealed pair's host deadlines.
    // A plan is not a reservation; the owner still supplies live MotionSlots
    // and must fall back to the canonical source when an opportunity is lost.
    [[nodiscard]] scene_motion::DeadlinePlan plan_deadlines(int hz, std::int64_t phase_ns) const noexcept;
    // Caller owns a disjoint optional encoder and an exclusive, preallocated
    // output bank. Keep that bank exclusive through the optional submission
    // and any downstream consumer, even if the qualification is retired.
    [[nodiscard]] MotionRecording try_record(const MotionSlot &, const EffectRenderer &, WGPUCommandEncoder,
                                             HeldSceneTarget::Lease output);
    // Report the actual queue index for that recording (or {} on failure),
    // transferring a worker receipt back to the render owner if needed.
    [[nodiscard]] bool submitted(MotionRecording, MotionFence) noexcept;
    [[nodiscard]] HeldSceneTarget::Lease take_ready(const MotionSlot &) noexcept;
    // The presentation owner rechecks the exact slot once more after acquire.
    bool eligible(const MotionSlot &) const noexcept;

private:
    struct PendingSlot {
        HeldSceneTarget::Lease bank;
        MotionRecording recording;
        MotionFence submitted;
        std::int64_t deadline_ns{}, expires_ns{};
        bool expired{};
        bool matches(const MotionSlot &slot) const noexcept {
            return bank && slot.deadline_ns==deadline_ns && slot.expires_ns==expires_ns;
        }
    };
    bool window_valid(const MotionSlot &, bool prepare) const noexcept;
    void retire() noexcept;
    ScenePlayback playback_;
    const std::uint64_t owner_;
    MotionSource left_, right_;
    // Preparation of the next slot may overlap presentation of the previous
    // one. Pin their independent receipts and both attachments until retirement.
    std::array<PendingSlot,3> slots_{};
    std::uint64_t next_serial_{}; // not reset; a late worker receipt cannot tag a newer recording
    unsigned last_recorded_{}, last_claimed_{};
};

} // namespace at1::wgpu_scene
