#pragma once

namespace ps2 {
struct Cpu;
namespace at1_authored_effect_ingress {
// Only the original synchronous author scope may use this receipt to retire
// its pinned raster writers. A refused stage leaves the original call intact.
[[nodiscard]] bool stage_wave(const Cpu &) noexcept;
[[nodiscard]] bool stage_mode5(const Cpu &) noexcept;
[[nodiscard]] bool stage_plain(const Cpu &) noexcept;
[[nodiscard]] bool stage_layered(const Cpu &) noexcept;
// Value-only lifecycle observations at the bound AOT labels; they never
// grant cutover or touch the original EE writes.
enum class HseMotionEvent { commit, effect_reset, owner_retire, pool_reset,
                            actor_reset, resource_release, resource_reset };
void hse_motion(const Cpu &,HseMotionEvent) noexcept;
}
}
