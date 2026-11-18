#pragma once

#include "ps2/generated.hpp"

namespace ps2::at1_event_vm {
namespace detail {
inline constexpr std::uint32_t end = 0x7ffff03f;
inline constexpr std::uint32_t first_variable = 0x7ffffff0;

struct Stream {
    std::uint32_t address{};
    std::uint32_t count{};
    std::uint32_t word(std::uint32_t index) const { return ld32(address + index * 4); }
};

inline Stream primary_stream(const Cpu &cpu, unsigned destination_offset, unsigned destination_size) {
    const auto descriptor = cpu.r[4].d[0];
    const auto stream = cpu.r[5].d[0];
    if (g_watch_on || ((descriptor | stream) & 3) ||
        descriptor < 0x100000 || descriptor > kRamSize - destination_offset - destination_size ||
        stream < 0x100004 || stream > kRamSize - 4 || ld32(static_cast<unsigned>(descriptor) + 8) != stream)
        return {};
    const auto start = static_cast<std::uint32_t>(stream);
    const auto count = ld32(start - 4);
    // The primary EVD stream is preceded by its file word count.
    if (!count || count > (kRamSize - start) / 4 ||
        (stream - 4 < descriptor + destination_offset + destination_size &&
         descriptor + destination_offset < stream + count * 4))
        return {};
    return {start, count};
}
}

inline bool substitute_variables(Cpu &cpu) {
    constexpr unsigned variable_offset = 23276;
    if (cpu.budget < 7 || ld32(0x194fd0) != 0x8cae0000u)
        return false;
    const auto stream = detail::primary_stream(cpu, variable_offset, 16 * 4);
    if (!stream.count)
        return false;

    std::uint32_t index = 0, previous = detail::end;
    int cost = stream.word(0) == detail::end ? 7 : 13;
    for (; index < stream.count; ++index) {
        const auto word = stream.word(index);
        if (word == detail::end)
            break;
        previous = word;
        cost += (word >> 4) == (detail::first_variable >> 4) ? 15 : 10;
        if (cost > cpu.budget)
            return false;
    }
    if (index == stream.count)
        return false;

    const auto slots = cpu.r[4].w[0] + variable_offset;
    for (std::uint32_t i = 0; i < index; ++i) {
        const auto word = stream.word(i);
        if ((word >> 4) == (detail::first_variable >> 4))
            st32(stream.address + i * 4, ld32(slots + (word - detail::first_variable) * 4));
    }

    if (index) {
        cpu.r[9].sd[0] = -2147483632LL;
        cpu.r[10].d[0] = detail::first_variable - 1;
        cpu.r[11].d[0] = detail::end;
        cpu.r[13].d[0] = stream.address + (index - 1) * 4;
        cpu.r[15].d[0] = index * 4;
    } else {
        cpu.r[15].d[0] = detail::end;
    }
    cpu.r[12].d[0] = index;
    set32(cpu.r[14], previous);
    cpu.budget -= cost;
    cpu.pc = cpu.r[31].w[0];
    return true;
}

bool link_labels(Cpu &cpu);
}
