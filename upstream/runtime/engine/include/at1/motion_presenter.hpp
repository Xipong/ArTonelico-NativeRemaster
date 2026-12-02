#pragma once
#include <span>

#include "at1/wgpu_scene_playback.hpp"

namespace at1::wgpu_scene {

// Presentation ownership: immutable source leases, interior deadlines,
// queue receipts and exclusive intermediate targets. Geometry evaluation
// stays with the scene renderer. This owner never advances simulation.
// Endpoints lease immutable color for the original present. A replay paints
// its own output color and depth from the exact authored clear or prefix,
// so only writable output banks need depth and attachment views.
class HeldSceneTarget {
public:
    using Lease = std::shared_ptr<const HeldSceneTarget>;
    static Lease retain(PoseTarget, std::uint64_t generation, At1HalTexture color, At1HalTexture depth,
                        std::uint32_t depth_max, float x_scale=1.f);
    static Lease retain_source(PoseTarget, std::uint64_t generation, At1HalTexture color,
                               std::uint32_t depth_max, float x_scale=1.f);
    ~HeldSceneTarget();
    HeldSceneTarget(const HeldSceneTarget &) = delete;
    HeldSceneTarget &operator=(const HeldSceneTarget &) = delete;
    PoseTarget layout() const noexcept { return layout_; }
    std::uint64_t generation() const noexcept { return generation_; }
    At1HalTexture color() const noexcept { return color_; }
    At1HalTexture depth() const noexcept { return depth_; }
    EffectTarget views() const noexcept { return views_; }
    bool disjoint(const HeldSceneTarget &) const noexcept;

private:
    HeldSceneTarget(PoseTarget, std::uint64_t, At1HalTexture, At1HalTexture, std::uint32_t, float);
    PoseTarget layout_;
    std::uint64_t generation_;
    At1HalTexture color_, depth_;
    EffectTarget views_;
};

// The exact camera evaluated for a complete picture. An individual world
// draw cannot certify this receipt for a mixed scene. It carries no input
// authority; the EE pointer owner must match its captured source identity.
struct MotionCamera {
    std::uint64_t identity{}, generation{}, left_sample{}, right_sample{};
    std::array<float,16> world_to_screen{}; // column-major source chart
    bool operator==(const MotionCamera &) const = default;
};

// Immutable state of one sealed renderer picture. Persistent scene owners
// retain mesh/material handles and object/camera state here; sampling never
// advances the game or rebuilds world geometry. Ordered transient layers can
// implement the same interface while their resource owners are migrated.
class MotionScene {
public:
    using Lease = std::shared_ptr<const MotionScene>;
    static constexpr unsigned max_encoder_count=3;
    // True only for a compatible successor with actual camera/object motion.
    virtual bool moves_to(const MotionScene &right) const noexcept = 0;
    // Relative recording cost for scheduling; zero means unknown.
    virtual std::size_t work_units() const noexcept { return 0; }
    // Called on the left with a strict interior sample and a disjoint output.
    // Only encode, never submit. When using reusable scratch, callers
    // must submit on the same ordered queue or release the previous command
    // buffer/encoder before any further recording may reuse that scratch.
    // Bound submitted work with the caller's queue admission window. A pose
    // can be refused while the GPU or a held recording owns every upload slot.
    virtual bool record_to(const MotionScene &right, scene_motion::Sample,
                           At1HalEncoder, const HeldSceneTarget &) const = 0;
    // Record one ordered transaction across the supplied encoders. The
    // caller finishes every used encoder and submits them in this order.
    virtual unsigned record_ordered(const MotionScene &right,scene_motion::Sample sample,
            std::span<const At1HalEncoder> encoders,const HeldSceneTarget &output) const {
        return !encoders.empty() && record_to(right,sample,encoders.front(),output) ? 1u : 0u;
    }
    // Report only the matrix actually used by record_to, with complete world
    // coverage. Unknown or mixed camera ownership deliberately has no receipt.
    virtual std::optional<MotionCamera> camera_at(const MotionScene &,scene_motion::Sample) const noexcept { return {}; }
    virtual ~MotionScene() = default;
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

// The compositor observed an intervening source still selecting
// the left endpoint's exact immutable color. Its HUD and input receipts have
// their own owners and are intentionally absent from this world proof.
struct HeldWorldSource {
    std::uint64_t token{};
    std::int64_t deadline_ns{};
    scene_motion::SourceTime timeline;
    At1HalTexture color{};
    explicit operator bool() const noexcept { return token!=0; }
    bool operator==(const HeldWorldSource &) const = default;
};

struct MotionSource {
    std::uint64_t token{}; // actual picture token, not the draw interval / VBlank
    std::int64_t deadline_ns{}; // scheduled source presentation, host steady clock
    MotionFence sealed;
    HeldSceneTarget::Lease target;
    std::int64_t produced_ns{}; // indexed source handoff, not fence completion or display
    scene_motion::SourceTime timeline; // immutable EE source timestamp and epoch
    // Contiguous confirmed ticks, in source order. Empty tail entries carry no
    // authority; an unobserved gap can never be inferred from matching pixels.
    std::array<HeldWorldSource,scene_motion::max_held_sources> held{};
    bool operator==(const MotionSource &) const = default;
};

struct MotionSlot {
    // Exact held newer source; the older one must already have succeeded at
    // the native present boundary. All times use the host's monotonic clock.
    const MotionSource *held{};
    MotionFence completed;
    std::uint64_t shown_token{};
    std::int64_t shown_ns{}, now_ns{}, deadline_ns{}, expires_ns{};
    // Positive authority from the render owner. False for source work due,
    // capture, menu or transition. CPU preparation needs no queue credit;
    // submission/presentation still require a spare GPU/surface slot.
    bool spare{};
    unsigned ordinal{1}; // owner-assigned interior slot within a source pair
    // Optional recording lead only. It never advances the presentation window.
    std::int64_t lead_ns{};
    bool prepared_held_slot{}; // bounded CPU lookahead for a certified held-world pair
    bool reserved_held_source{}; // exact H turn selected before ordinary optional poses
    unsigned rate_hz{}; // grid evidence for the exact reserved transport turn
};
inline constexpr std::int64_t held_record_limit_ns=12'000'000;
std::int64_t reserved_held_lookahead_ns(const MotionSource &left,const MotionSource &right,
                                      std::int64_t deadline,unsigned ordinal,unsigned hz) noexcept;

struct MotionRecording {
    std::uint64_t serial{};
    std::uint64_t owner{};
    explicit operator bool() const noexcept { return serial && owner; }
    bool operator==(const MotionRecording &) const = default;
};

// Render-only admission for a complete scene. Interior slots are ordered and
// nonoverlapping; no submit, surface access, poll, sleep or ACK.
class MotionPresenter {
public:
    explicit MotionPresenter(At1HalDevice device);
    void reset() noexcept;
    [[nodiscard]] ScenePlayback::SourceTicket publish(const MotionSource &, const EffectRenderer &,
        const AuthoredPose &, const effect_author::Group &, hse_source::Opacity);
    // Admits a source, not necessarily a moving pair. A cut may seed a new
    // pair; authored tickets and renderer scene states never pair with each other.
    // An already expired interval needs the exact right source for the next
    // pair, but no matching, geometry planning or recording for this one.
    [[nodiscard]] bool publish(const MotionSource &, MotionScene::Lease, bool link_previous=true);
    bool paired() const noexcept;
    // Pair-local spare presentation window. Neither canonical deadline nor GPU
    // receipt is rewritten. Its visual sample follows the same clock mapping.
    [[nodiscard]] bool arm_midpoint(std::int64_t ready_ns,std::int64_t due_ns,std::int64_t expires_ns) noexcept;
    bool can_prepare(const MotionSlot &slot) const noexcept { return window_valid(slot,true); }


    // Caller owns a disjoint optional encoder and an exclusive, preallocated
    // output bank. Immutable sources must be submitted in the same queue
    // epoch, but CPU recording may overlap their execution. Readiness still
    // requires the exact source and output completions. Keep the bank exclusive
    // through the optional submission and any downstream consumer, even if
    // the qualification is retired.
    [[nodiscard]] MotionRecording try_record(const MotionSlot &, const EffectRenderer &, At1HalEncoder,
                                             HeldSceneTarget::Lease output);
    [[nodiscard]] MotionRecording try_record(const MotionSlot &, const EffectRenderer &,
        std::span<const At1HalEncoder>, HeldSceneTarget::Lease, unsigned &used);
    [[nodiscard]] MotionRecording try_record(const MotionSlot &, At1HalEncoder,
                                             HeldSceneTarget::Lease output);
    // Report the actual queue index for that recording (or {} on failure),
    // transferring a worker receipt back to the render owner if needed.
    [[nodiscard]] bool submitted(MotionRecording, MotionFence) noexcept;
    // The render owner can relinquish a claimed bank after its surface and
    // witness checks. The caller keeps the physical lease through its GPU use.
    void release_claim(const MotionSlot &) noexcept;
    void expire_outputs(std::int64_t now_ns) noexcept;
    [[nodiscard]] HeldSceneTarget::Lease take_ready(const MotionSlot &) noexcept;
    // The exact finished draw and the blit will enter one ordered submission.
    [[nodiscard]] HeldSceneTarget::Lease take_recorded(const MotionSlot &, MotionRecording) noexcept;
    // The caller owns the queue and appends the blit behind this exact tail.
    [[nodiscard]] HeldSceneTarget::Lease take_ordered(const MotionSlot &, MotionFence tail) noexcept;
    // Only a claimed, completed recording exposes its camera. The caller
    // publishes it to input after a successful surface present, never on draw
    // submission, acquire failure, expiry fallback or a source ACK.
    std::optional<MotionCamera> claimed_camera(const MotionSlot &) const noexcept;
    std::optional<scene_motion::Sample> claimed_sample(const MotionSlot &) const noexcept;
    // The presentation owner rechecks the exact slot once more after acquire.
    bool eligible(const MotionSlot &) const noexcept;
    bool ready(const MotionSlot &) const noexcept;
    MotionFence queued_draw(const MotionSlot &slot) const noexcept {
        if (!slot.ordinal || slot.ordinal>slots_.size() || !slot.held || *slot.held!=right_) return {};
        const auto &entry=slots_[slot.ordinal-1];
        return entry.matches(slot) && !entry.expired ? entry.submitted : MotionFence{};
    }

private:
    struct PendingSlot {
        HeldSceneTarget::Lease bank;
        MotionRecording recording;
        MotionFence submitted;
        std::int64_t deadline_ns{}, expires_ns{};
        bool expired{};
        std::optional<MotionCamera> camera;
        scene_motion::Sample sample;
        bool matches(const MotionSlot &slot) const noexcept {
            return bank && slot.deadline_ns==deadline_ns && slot.expires_ns==expires_ns;
        }
    };
    bool admit_source(const MotionSource &, bool scene) noexcept;
    [[nodiscard]] HeldSceneTarget::Lease take(const MotionSlot &, MotionFence exact_tail) noexcept;
    void advance_source(const MotionSource &) noexcept;
    bool window_valid(const MotionSlot &, bool prepare) const noexcept;
    MotionRecording try_record(const MotionSlot &, const EffectRenderer *,
        std::span<const At1HalEncoder>, HeldSceneTarget::Lease, unsigned &used);
    void retire() noexcept;
    ScenePlayback playback_;
    const std::uint64_t owner_;
    MotionSource left_, right_;
    std::int64_t midpoint_due_{}, midpoint_expires_{};
    MotionScene::Lease left_scene_, right_scene_; // left exists only for a qualified scene pair
    // Preparation of the next slot may overlap presentation of the previous
    // one. Pin their independent receipts and both attachments until retirement.
    std::array<PendingSlot,scene_motion::max_interior_slots> slots_{};
    std::uint64_t next_serial_{}; // not reset; a late worker receipt cannot tag a newer recording
    unsigned last_recorded_{}, last_claimed_{};
};

} // namespace at1::wgpu_scene
