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
class VisualTarget {
public:
    using Lease = std::shared_ptr<const VisualTarget>;
    static Lease retain(VisualLayout, std::uint64_t generation, At1HalTexture color, At1HalTexture depth,
                        std::uint32_t depth_max, float x_scale=1.f);
    static Lease retain_source(VisualLayout, std::uint64_t generation, At1HalTexture color,
                               std::uint32_t depth_max, float x_scale=1.f);
    ~VisualTarget();
    VisualTarget(const VisualTarget &) = delete;
    VisualTarget &operator=(const VisualTarget &) = delete;
    VisualLayout layout() const noexcept { return layout_; }
    std::uint64_t generation() const noexcept { return generation_; }
    At1HalTexture color() const noexcept { return color_; }
    At1HalTexture depth() const noexcept { return depth_; }
    EffectTarget views() const noexcept { return views_; }
    bool disjoint(const VisualTarget &) const noexcept;
private:
    VisualTarget(VisualLayout, std::uint64_t, At1HalTexture, At1HalTexture, std::uint32_t, float);
    VisualLayout layout_;
    std::uint64_t generation_;
    At1HalTexture color_, depth_;
    EffectTarget views_;
};

struct VisualCamera {
    std::uint64_t identity{}, generation{}, source_sample{};
    std::array<float,16> world_to_screen{};
    float x_scale{1};
};

// The display asks one current scene for a pose in simulation time. Each
// object supplies its own immutable trajectory/clip. There is no second
// finished scene, interior-slot classification or source-image deadline.
class VisualScene {
public:
    using Lease = std::shared_ptr<const VisualScene>;
    virtual bool record_at(std::int64_t game_time_ns, At1HalEncoder, const VisualTarget &) const = 0;
    virtual std::optional<VisualCamera> camera_at(std::int64_t) const noexcept { return {}; }
    // Zero means that a producer has not certified its content. A nonzero
    // key changes with evaluated values/resources, never just output time.
    virtual std::uint64_t content_key() const noexcept { return 0; }
    virtual ~VisualScene() = default;
};

struct VisualFence {
    std::uint64_t epoch{}, index{};
    bool operator==(const VisualFence &) const = default;
    bool reached_by(VisualFence completed) const noexcept {
        return epoch && index && epoch==completed.epoch && index<=completed.index;
    }
};

} // namespace at1::vulkan_scene
