#pragma once

namespace ps2 {
struct Cpu;
namespace at1_authored_effect_ingress {
// Only the original synchronous author scope may use this receipt to retire
// its pinned raster writers. A refused stage leaves the original call intact.
[[nodiscard]] bool stage_mode17(const Cpu &) noexcept;
// Emitted only by the private qualification build profile. The regular
// PLAYER keeps the complete original mode-5 call until it is qualified.
[[nodiscard]] bool stage_mode5(const Cpu &) noexcept;
}
}
