#pragma once

#include <cstdint>

namespace ps2::vu {

// COP2 macro instructions and VU upper microinstructions share these arithmetic fields.
enum class UpperOp : std::uint8_t { Nop, Add, Sub, Madd, Msub, Max, Min, Mul, Abs, Ftoi, Itof, Clip, Opmula, Opmsub };
enum class UpperSource : std::uint8_t { Vec, Bc, Q, I };
constexpr int kAcc = 32;

struct UpperOpcode {
    UpperOp op{};
    UpperSource source{};
};

struct UpperInstruction {
    UpperOpcode opcode;
    int target;
    unsigned mask;
    int fraction;
    bool flags;
};

constexpr UpperInstruction upper_instruction(std::uint32_t hi) {
    using enum UpperOp;
    using enum UpperSource;
    constexpr UpperOp broadcast[]{Add, Sub, Madd, Msub, Max, Min, Mul};
    constexpr UpperOpcode arithmetic[]{
        {Mul,Q}, {Max,I}, {Mul,I}, {Min,I},
        {Add,Q}, {Madd,Q}, {Add,I}, {Madd,I}, {Sub,Q}, {Msub,Q}, {Sub,I}, {Msub,I},
        {Add,Vec}, {Madd,Vec}, {Mul,Vec}, {Max,Vec}, {Sub,Vec}, {Msub,Vec}, {Opmsub,Vec}, {Min,Vec},
    };
    constexpr int fractions[]{0, 4, 12, 15};
    const unsigned function = hi & 63u;
    const bool extended = function >= 0x3c;
    const unsigned index = extended ? ((hi >> 6) & 31u) * 4 + (function & 3u) : function;
    int target = extended ? kAcc : int((hi >> 6) & 31u);
    UpperOpcode opcode{};
    if (index < 0x1c) opcode = {broadcast[index / 4], Bc};
    else if (index < 0x30) opcode = arithmetic[index - 0x1c];

    // The accumulator form reuses the ordinary arithmetic encodings except
    // for the conversions and these vector operations.
    if (extended) {
        if (index >= 0x10 && index < 0x18) opcode = {index < 0x14 ? Itof : Ftoi, Vec};
        else if (index == 0x1d) opcode = {Abs, Vec};
        else if (index == 0x1f) opcode = {Clip, Vec};
        else if (index == 0x2e) opcode = {Opmula, Vec};
        else if (index == 0x2b || index == 0x2f) opcode = {};
        if (opcode.op == Itof || opcode.op == Ftoi || opcode.op == Abs)
            target = int((hi >> 16) & 31u);
    }
    const auto op = opcode.op;
    const auto mask = op == Opmula || op == Opmsub ? 14u : (hi >> 21) & 15u;
    const bool flags = op == Add || op == Sub || op == Mul || op == Madd || op == Msub || op == Opmula || op == Opmsub;
    return {opcode, target, mask, fractions[index & 3u], flags};
}

constexpr UpperInstruction macro_instruction(std::uint32_t word) {
    if ((word & 0xFE000000u) == 0x4A000000u) return upper_instruction(word);
    return {};
}

} // namespace ps2::vu
