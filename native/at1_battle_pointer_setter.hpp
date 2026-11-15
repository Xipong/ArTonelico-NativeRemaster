#pragma once
#include "ps2/cpu.hpp"
// Canonical target-setter declaration/reserve is shared with the bridge ABI.
#include "at1_battle_pointer.hpp"
#include <cstdint>

namespace ps2::kernel {
// PRE 2b9df4 only, independently boot-bound coordinator, running EE CPU.
// Original 2baa74(W, ordinal), unit_006E entry214 -> ring rebuild -> native
// selector init + matrices + phase. Includes the 1024-byte selector clear.
// <= 7302 + 162*count <= 8922 AOT budget units for count1..10; reserve9216.
// Deepest native stack is 192 bytes below the supplied selector-update SP.
// No budget refill, scheduler pumping, interrupt shielding or synthetic return.
// Insufficient reserve/identity refuses before writes. An unexpected partial
// return/yield/trap is fatal (not RAM rollback). Entire Cpu restored on success
// except charged budget: no recipe r15 latch or recipe-ID stores in this ABI.
inline constexpr int battle_pointer_setter_budget = 9216;
bool set_battle_pointer_focus(Cpu &, std::uint32_t continuation,
                              std::uint32_t ring, int ordinal);
}
