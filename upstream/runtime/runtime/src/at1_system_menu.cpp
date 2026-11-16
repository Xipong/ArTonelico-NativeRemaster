#include "at1_system_menu.hpp"
#include "ps2/cpu.hpp"
#include "ps2/memory.hpp"
#include <cstddef>

namespace at1::system_menu {
Prepared prepare(const Layout &layout, const Values &values) {
    Prepared result{};
    for (std::size_t i = 0; i < result.visibility.size(); ++i)
        result.visibility[i] = i == values.selected ? 0 : 0xffff;
    result.choices = values.choices;
    result.levels = values.levels;
    for (std::size_t i = 0; i < result.fills.size(); ++i) {
        result.fills[i] = values.levels[i] * layout.extent / layout.divisor;
        result.knobs[i] = static_cast<std::uint16_t>(
            values.origins[i] + result.fills[i] + layout.knob_bias);
    }
    result.mode = values.mode;
    return result;
}
}

namespace ps2::at1_system_menu {
namespace {
bool span(std::uint32_t address, std::uint32_t bytes) {
    return address < kRamSize && bytes <= kRamSize - address;
}
template <class T> T read(std::uint32_t address) {
    return ps2::load<T>(PS2_RAM + address);
}
template <class T> void write(std::uint32_t address, T value) {
    ps2::store(PS2_RAM + address, value);
}
bool overlap(std::uint32_t a, std::uint32_t na, std::uint32_t b, std::uint32_t nb) {
    return a < b + nb && b < a + na;
}
}

bool prepare(Cpu &c, const Binding &binding) {
    const auto &layout = binding.layout;
    const auto owner = c.r[4].w[0];
    // The original function can yield inside its six-row loop. Do not steal
    // that scheduling boundary, or bypass a debugger's watched stores.
    if (g_watch_on || c.budget < 0 ||
        std::uint32_t(c.budget) < binding.instruction_budget ||
        c.r[4].d[0] != owner || (owner & 15u) ||
        c.r[31].d[0] != binding.continuation ||
        c.r[28].d[0] != binding.global_pointer ||
        c.r[29].d[0] + binding.caller_stack_bytes != owner ||
        !span(owner, binding.owner_bytes) ||
        binding.selected_offset + 2u > binding.owner_bytes ||
        !span(binding.widgets, binding.widget_bytes) || !span(binding.settings, 6) ||
        !span(binding.selection_table, 24) || !span(binding.arrow_table, 24) ||
        !layout.divisor || layout.extent > 65535 ||
        overlap(owner, binding.owner_bytes, binding.widgets, binding.widget_bytes) ||
        overlap(binding.settings, 6, binding.widgets, binding.widget_bytes) ||
        read<std::uint32_t>(owner) != binding.widgets)
        return false;

    const auto selected = read<std::uint16_t>(owner + binding.selected_offset);
    if (selected >= layout.selection.size()) return false;
    at1::system_menu::Values values{};
    values.selected = selected;
    // These tables belong to the original menu. A modified table is a different
    // contract; retain its original AOT behavior instead of using stale indices.
    for (std::size_t i = 0; i < layout.selection.size(); ++i) {
        if (read<std::uint32_t>(binding.selection_table + 4u * i) != layout.selection[i] ||
            read<std::uint32_t>(binding.arrow_table + 4u * i) != layout.arrows[i])
            return false;
    }
    for (std::size_t i = 0; i < values.choices.size(); ++i) {
        const auto choice = read<std::uint8_t>(binding.settings + i);
        if (choice > 1 || !span(binding.choice_tables[i], 8)) return false;
        for (std::uint32_t j = 0; j < 2; ++j)
            if (read<std::uint32_t>(binding.choice_tables[i] + j * 4) != binding.choice_sources[i][j])
                return false;
        values.choices[i] = binding.choice_sources[i][choice];
    }
    for (std::size_t i = 0; i < values.levels.size(); ++i) {
        values.levels[i] = read<std::uint8_t>(binding.settings + layout.meters[i].setting);
        if (values.levels[i] > layout.divisor) return false;
        values.origins[i] = read<std::uint16_t>(binding.widgets + layout.meters[i].origin_offset);
    }
    values.mode = read<std::uint8_t>(binding.settings + 5);
    if (values.mode > 2) return false;
    const auto result = at1::system_menu::prepare(layout, values);

    // Admission gives a normal RAM view, so native work needs no MMIO dispatch.
    // All admission checks finish before the first write. Only original widget
    // fields are changed; the source settings, input and save bytes stay intact.
    for (std::size_t i = 0; i < result.visibility.size(); ++i) {
        write<std::uint16_t>(binding.widgets + layout.selection[i] * layout.stride + layout.visibility_offset,
             result.visibility[i]);
        write<std::uint16_t>(binding.widgets + layout.arrows[i] * layout.stride + layout.visibility_offset,
             result.visibility[i]);
        write<std::uint16_t>(binding.widgets + (layout.arrows[i] + 1u) * layout.stride + layout.visibility_offset,
             result.visibility[i]);
    }
    for (std::size_t i = 0; i < result.choices.size(); ++i)
        write<std::uint32_t>(binding.widgets + layout.choices[i], result.choices[i]);
    for (std::size_t i = 0; i < result.fills.size(); ++i) {
        const auto &meter = layout.meters[i];
        write<std::uint32_t>(binding.widgets + meter.baseline_offset, meter.baseline);
        write<std::uint32_t>(binding.widgets + meter.fill_offset, result.fills[i]);
        write<std::uint16_t>(binding.widgets + meter.knob_offset, result.knobs[i]);
        write<std::uint32_t>(binding.widgets + meter.value_offset, result.levels[i]);
    }
    for (auto offset : layout.modes) write<std::uint16_t>(binding.widgets + offset, result.mode);

    // Compatibility boundary: match even caller-saved registers and HI/LO,
    // preserving upper 64-bit lanes and the exact original instruction charge.
    c.r[3].sd[0] = binding.selection_table;
    c.r[5].sd[0] = binding.arrow_table;
    c.r[6].sd[0] = binding.selection_table;
    c.r[7].sd[0] = binding.arrow_table;
    c.r[8].sd[0] = binding.settings;
    c.r[9].sd[0] = layout.stride;
    c.r[10].sd[0] = layout.stride;
    c.r[11].sd[0] = binding.widgets;
    c.r[12].sd[0] = layout.extent;
    c.r[13].sd[0] = layout.divisor;
    c.r[14].sd[0] = result.fills.back();
    c.r[15].sd[0] = result.mode;
    c.lo.sd[0] = result.fills.back();
    c.hi.sd[0] = values.levels.back() * layout.extent % layout.divisor;
    c.budget -= static_cast<std::int32_t>(binding.instruction_budget);
    c.pc = binding.continuation;
    return true;
}
}
