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
[[nodiscard]] bool stage_external(const Cpu &) noexcept;
[[nodiscard]] bool stage_offset(const Cpu &) noexcept;
}
}
