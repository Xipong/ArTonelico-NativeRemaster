#pragma once

#include "at1/vulkan_effect.hpp"
#include <array>
#include <cstdint>
#include <memory>
#include <optional>

namespace at1::vulkan_scene {

struct VisualLayout {
    std::uint64_t generation{};
    std::uint32_t width{}, height{};
    bool operator==(const VisualLayout &) const = default;
};

// A normal render target, leased through its final queued consumer. Scene
// resources never retain another completed image to reconstruct their pose.
class VisualTarget : public std::enable_shared_from_this<VisualTarget> {
public:
    using Lease = std::shared_ptr<const VisualTarget>;
    static Lease retain(VisualLayout, std::uint64_t generation, At1VkTexture color, At1VkTexture depth,
                        std::uint32_t depth_max, float x_scale=1.f);
    static Lease retain_source(VisualLayout, std::uint64_t generation, At1VkTexture color,
                               std::uint32_t depth_max, float x_scale=1.f);
    ~VisualTarget();
    VisualTarget(const VisualTarget &) = delete;
    VisualTarget &operator=(const VisualTarget &) = delete;
    VisualLayout layout() const noexcept { return layout_; }
    std::uint64_t generation() const noexcept { return generation_; }
    At1VkTexture color() const noexcept { return target_.color; }
    At1VkTexture depth() const noexcept { return target_.depth; }
    EffectTarget views() const noexcept { return target_; }
    bool disjoint(const VisualTarget &) const noexcept;
    // Each output allocation carries the recorder's evidence for its own pixels.
    // Replacing a chart or releasing its lease also retires the evidence.
    struct Recording { virtual ~Recording() = default; };
    mutable std::unique_ptr<Recording> recording;
private:
    VisualTarget(VisualLayout, std::uint64_t, At1VkTexture, At1VkTexture, std::uint32_t, float);
    VisualLayout layout_;
    std::uint64_t generation_;
    EffectTarget target_;
};

struct VisualCamera {
    std::uint64_t identity{}, generation{}, source_sample{};
    std::array<float,16> world_to_screen{};
    float x_scale{1};
};

struct VisualReuse {
    std::uint64_t content{};
    std::optional<VisualCamera> camera;
};

// The display asks one current scene for a pose in simulation time. Each
// object supplies its own immutable trajectory/clip. There is no second
// finished scene, interior-slot classification or source-image deadline.
class VisualScene {
public:
    using Lease = std::shared_ptr<const VisualScene>;
    // One output decision owns one numerical observation. Exact-image probes
    // and a subsequent recording consume it together; an independent output,
    // even at the same timestamp, must observe newly published coefficients.
    class Sample {
    public:
        struct Work {
            std::uint64_t world_requests{},world_evaluations{},model_requests{},model_evaluations{},retained_worlds{};
            std::uint64_t effect_requests{},effect_evaluations{};
        };
        explicit Sample(std::int64_t time):time_ns(time) {}
        const std::int64_t time_ns;
        virtual std::optional<VisualReuse> reuse_recording(const VisualScene &,const VisualTarget &) const=0;
        virtual bool record_at(At1VkEncoder,const VisualTarget &) const=0;
        virtual bool record_over(const VisualScene &,At1VkEncoder,const VisualTarget &) const=0;
        virtual Work work() const noexcept {return {};}
        virtual ~Sample()=default;
    };
    // The caller retains this scene for the entire sample decision.
    virtual std::unique_ptr<Sample> sample_at(std::int64_t game_time_ns) const;
    virtual bool record_at(std::int64_t game_time_ns, At1VkEncoder, const VisualTarget &) const = 0;
    // Half-open raster rectangle (x, y, width, height). RGB outside it is
    // exactly zero for this recording. An empty rectangle certifies all black.
    virtual std::optional<std::array<std::uint32_t,4>> black_content_bounds(const VisualTarget &) const noexcept { return {}; }
    // Return the camera and content actually painted into this target.
    // A zero key means its producer has not certified the content.
    virtual VisualReuse recorded_sample(const VisualTarget &,std::int64_t) const noexcept { return {}; }
    // A render owner may certify that this sample produces exactly the
    // previously recorded scene image. An equal time/key alone proves nothing:
    // coefficients may change at the same timestamp.
    // GPU-produced scene inputs become readable only after their creating
    // command buffer enters the queue. Dropping a recording publishes nothing.
    virtual void recording_submitted(const VisualTarget &) const {}
    virtual bool reusable_recording(const VisualTarget &) const noexcept { return false; }
    virtual std::optional<VisualReuse> reuse_recording(const VisualScene &, const VisualTarget &, std::int64_t) const { return {}; }
    // The previous submission painted this same target. A producer can redraw
    // just the parts that changed when it can prove their complete dependencies.
    virtual bool record_over(const VisualScene &,std::int64_t time,At1VkEncoder encoder,const VisualTarget &output) const {
        return record_at(time,encoder,output);
    }
    // Changed source pixels relative to this target before its latest record_over.
    virtual std::optional<std::array<std::uint32_t,4>> changed_bounds(const VisualTarget &) const noexcept { return {}; }
    virtual ~VisualScene() = default;
};

inline std::unique_ptr<VisualScene::Sample> VisualScene::sample_at(std::int64_t time) const {
    // Producers without dynamic scene operands keep the same public record
    // contract. The retained World implementation supplies a lazy evaluator.
    class Direct final : public Sample {
        const VisualScene &scene_;
    public:
        Direct(const VisualScene &scene,std::int64_t time):Sample(time),scene_(scene) {}
        std::optional<VisualReuse> reuse_recording(const VisualScene &previous,const VisualTarget &target) const override {
            return scene_.reuse_recording(previous,target,time_ns);
        }
        bool record_at(At1VkEncoder encoder,const VisualTarget &target) const override {
            return scene_.record_at(time_ns,encoder,target);
        }
        bool record_over(const VisualScene &previous,At1VkEncoder encoder,const VisualTarget &target) const override {
            return scene_.record_over(previous,time_ns,encoder,target);
        }
    };
    return std::make_unique<Direct>(*this,time);
}

struct VisualFence {
    std::uint64_t epoch{}, index{};
    bool operator==(const VisualFence &) const = default;
    bool reached_by(VisualFence completed) const noexcept {
        return epoch && index && epoch==completed.epoch && index<=completed.index;
    }
};

} // namespace at1::vulkan_scene
