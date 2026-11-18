#pragma once

#include "ps2/generated.hpp"
#include <array>

namespace ps2::at1_event_vm {
namespace detail {
inline constexpr std::uint32_t opcode_base = 0x7ffff000;
inline constexpr std::uint32_t end = opcode_base + 0x3f;
inline constexpr std::uint32_t label = opcode_base + 0x57;
inline constexpr std::uint32_t first_variable = 0x7ffffff0;
inline constexpr std::uint32_t widths = 0x73abb0;
inline constexpr unsigned opcode_count = 0x1c8;
inline constexpr unsigned labels = 50;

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

inline bool link_labels(Cpu &cpu) {
    constexpr unsigned label_offset = 1184;
    if (cpu.budget < 363 || ld32(0x195040) != 0x0000102du)
        return false;
    const auto stream = detail::primary_stream(cpu, label_offset, detail::labels * 4);
    if (!stream.count)
        return false;

    std::array<std::uint32_t, detail::labels> labels;
    labels.fill(0xffffffffu);
    std::uint32_t index = 0, previous = 0;
    int cost = stream.word(0) == detail::end ? 363 : 371;
    while (index < stream.count) {
        const auto code = stream.word(index);
        if (code == detail::end)
            break;
        const auto opcode = code - detail::opcode_base;
        if (opcode >= detail::opcode_count)
            return false;
        const auto width = ld32(detail::widths + opcode * 4);
        if (!width || width >= stream.count - index)
            return false;
        previous = index;
        cost += 16;
        if (code == detail::label) {
            const auto id = stream.word(index + 1);
            if (id >= labels.size())
                return false;
            labels[id] = index;
            cost += 5;
        }
        if (cost > cpu.budget)
            return false;
        index += width;
    }
    if (index == stream.count)
        return false;

    const auto table = cpu.r[4].w[0] + label_offset;
    for (unsigned i = 0; i < labels.size(); ++i)
        st32(table + i * 4, labels[i]);

    if (index) {
        cpu.r[10].d[0] = detail::widths;
        cpu.r[11].d[0] = detail::label;
        cpu.r[12].sd[0] = -2147479552LL;
        cpu.r[13].d[0] = detail::end;
        cpu.r[14].d[0] = stream.address + previous * 4;
        cpu.r[15].d[0] = index * 4;
    } else {
        cpu.r[13].sd[0] = -1;
        cpu.r[14].d[0] = detail::end;
        cpu.r[15].d[0] = 0x740000;
    }
    cpu.r[2].d[0] = index + 1;
    cpu.budget -= cost;
    cpu.pc = cpu.r[31].w[0];
    return true;
}
}
