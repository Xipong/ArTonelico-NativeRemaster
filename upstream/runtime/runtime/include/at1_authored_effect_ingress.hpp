#pragma once

#include <cstdint>
#include <atomic>
#include <memory>
#include <stdexcept>

namespace ps2 {
struct Cpu;
namespace at1_authored_effect_ingress {
enum class Admission : unsigned { pending, refused, staged, failed };

// The group and its source draw alternatives share one ordered destination.
struct Target {
    std::uint64_t color{}, depth{};
    explicit operator bool() const noexcept { return color && depth && color != depth; }
    bool operator==(const Target &) const = default;
};

struct Receipt {
    const std::uint64_t scene, layout, serial;
    const Target target;
    using Close=void (*)(const Receipt &,bool);
    Close close_source{}; // EE only, before publishing the completed source batch
    Receipt(std::uint64_t scene,std::uint64_t layout,std::uint64_t serial,Target target={})
        :scene(scene),layout(layout),serial(serial),target(target) {}

    void complete(Admission value) noexcept { result.store(value,std::memory_order_release); }
    // Only a renderer operand after the marker may observe the decision.
    bool accepted() const {
        switch(result.load(std::memory_order_acquire)) {
        case Admission::staged: return true;
        case Admission::refused: return false;
        case Admission::pending: throw std::logic_error("source alternative overtook its HSE marker");
        default: throw std::runtime_error("native HSE admission failed on the renderer");
        }
    }
    bool replaces(Target destination) const {
        return target && destination==target && accepted();
    }
private:
    std::atomic<Admission> result{Admission::pending};
};

struct Submission {
    int guest{-1};
    std::uint64_t frame{};
    std::shared_ptr<const Receipt> receipt{};
};
[[nodiscard]] Submission stage_wave(const Cpu &);
[[nodiscard]] Submission stage_mode5(const Cpu &);
[[nodiscard]] Submission stage_plain(const Cpu &);
[[nodiscard]] Submission stage_layered(const Cpu &);
// Value-only lifecycle observations at the bound AOT labels; they never
// grant cutover or touch the original EE writes.
enum class HseMotionEvent { commit, effect_reset, owner_retire, pool_reset,
                            actor_reset, resource_release, resource_reset };
void hse_motion(const Cpu &,HseMotionEvent) noexcept;
}
}
