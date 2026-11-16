#pragma once

#include <array>
#include <cstdint>

namespace ps2 { struct Cpu; }

namespace at1::system_menu {
// A recovered six-row game widget model. No CPU, guest addresses, GS state or
// host settings transaction is needed to prepare these display values.
struct MeterLayout {
    std::uint32_t setting, baseline_offset, baseline, fill_offset,
                  origin_offset, knob_offset, value_offset;
};
struct Layout {
    std::array<std::uint32_t, 6> selection, arrows;
    std::array<std::uint32_t, 3> choices;
    std::array<MeterLayout, 2> meters;
    std::array<std::uint32_t, 2> modes;
    std::uint32_t stride, visibility_offset, extent, divisor;
    std::int32_t knob_bias;
};
struct Values {
    std::uint32_t selected;
    std::array<std::uint32_t, 3> choices;
    std::array<std::uint32_t, 2> levels, origins;
    std::uint16_t mode;
};
struct Prepared {
    std::array<std::uint16_t, 6> visibility;
    std::array<std::uint32_t, 3> choices;
    std::array<std::uint32_t, 2> levels, fills;
    std::array<std::uint16_t, 2> knobs;
    std::uint16_t mode;
};
// The checked layout has a nonzero divisor; the admitted levels are 0..divisor.
Prepared prepare(const Layout &, const Values &);
}

namespace ps2::at1_system_menu {
// Emitted into the actual AOT unit by the checked UI instrumenter. The profile
// owns version bindings; this adapter contains no retail VA or texture ID.
struct Binding {
    std::uint32_t entry, continuation, global_pointer, owner_bytes,
                  caller_stack_bytes, selected_offset, widgets, widget_bytes,
                  settings, selection_table, arrow_table, instruction_budget;
    std::array<std::uint32_t, 3> choice_tables;
    std::array<std::array<std::uint32_t, 2>, 3> choice_sources;
    at1::system_menu::Layout layout;
};
// True returns to the checked original caller; false is a byte-preserving
// fallthrough to the complete original AOT function, including its preemption.
bool prepare(Cpu &, const Binding &);
}
