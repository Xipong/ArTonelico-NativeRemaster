#include "at1_pointer_runtime.hpp"
#include "ps2/cpu.hpp"
#include <limits>

namespace ps2::at1_pointer {
void ChoiceLifetime::before_instruction(const Cpu &c, std::uint32_t pc, ::at1::source_ui::SourceRamView ram) {
    if (pc == 0x195d74) {
        // Parser a1 is the destination descriptor before any guest rewrite.
        if (live_.descriptor == c.r[5].w[0]) reset();
    } else if (pc == 0x18bdd0) {
        const auto descriptor = c.r[4].w[0];
        const int group = static_cast<std::int32_t>(c.r[5].w[0]);
        if (!ram.range(descriptor, 0x5abc)) { reset(); return; }
        const auto active = ram[descriptor + 1110];
        if (active == 0) {
            reset();
            if (group >= 0 && group < 20 && generation_ < std::numeric_limits<std::uint64_t>::max()) {
                live_ = {descriptor, ++generation_, group};
            }
        } else if (active != 1 || live_.descriptor != descriptor || live_.group != group) {
            reset();
        }
    } else if (pc == 0x18c0a8) {
        // s1 still holds the descriptor after the guest's own result mapping.
        const auto descriptor = c.r[17].w[0];
        if (descriptor == live_.descriptor && (!ram.range(descriptor, 0x5abc) || ram[descriptor + 1110] != 1)) reset();
    }
}
} // namespace ps2::at1_pointer
