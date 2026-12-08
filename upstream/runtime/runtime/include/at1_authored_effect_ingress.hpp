#pragma once

#include "ps2/at1_hitch_history.hpp"
#include <atomic>
#include <memory>
#include <stdexcept>

namespace ps2 {
struct Cpu;
namespace at1_authored_effect_ingress {
enum class Admission : unsigned { pending, refused, staged, failed };

// Publication lets the guest run its independent setup and callbacks. A
// matching source writer must observe the render owner's exact decision.
struct Receipt {
    const std::uint64_t scene, layout, serial;
    Receipt(std::uint64_t scene,std::uint64_t layout,std::uint64_t serial)
        :scene(scene),layout(layout),serial(serial) {}

    void complete(Admission value) noexcept {
        result.store(value,std::memory_order_release);
        result.notify_one();
    }
    bool accepted() const {
        const hitch_history::Scope receipt(hitch_history::enabled() ? "hse-admission-receipt" : nullptr,
            "ee",scene,serial,layout);
        result.wait(Admission::pending,std::memory_order_acquire);
        const auto value=result.load(std::memory_order_acquire);
        if(value==Admission::failed) throw std::runtime_error("native HSE admission failed on the renderer");
        return value==Admission::staged;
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
