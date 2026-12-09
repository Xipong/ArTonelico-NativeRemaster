#pragma once

#include "cpu.hpp"
#include "fpu.hpp"
#include "vu.hpp"

#if defined(__SSE4_1__)
#include <smmintrin.h>
#elif defined(__SSE2__)
#include <emmintrin.h>
#endif

#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#define PS2_VU_INLINE inline __attribute__((always_inline))

namespace ps2::vu {

std::uint32_t itop();
void interpret(std::uint32_t pc);
// AOT VU0 checks for a host stop at the same interval as the reference loop.
bool stopped();
// A compiled VU0 program that calls subroutines (vurecomp_gen.cpp, vu0_calls): the key of the program that starts at `entry` in the VU0
// code memory as it is now, and the way out when a call goes somewhere the program does not know (the registers and data memory are
// already back as they were at the start; the whole program runs in the interpreter).
std::uint64_t vu0_key(std::uint32_t entry);
void vu0_restart(std::uint32_t entry);

using ProgramFn = void (*)(Vu0Regs &r, std::uint8_t *mem);

struct Program {
    std::uint64_t key;
    ProgramFn function;
};

void register_programs(const Program *programs, std::uint32_t count);

// Arithmetic instruction fields have the same meaning for compiled and interpreted microprograms.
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

inline std::uint32_t lower_major(std::uint32_t lo) { return lo >> 25; }
// Flag reads, ILW/ILWR, and XTOP/XITOP bypass the VI delay seen by branch operands.
inline bool branch_delay_exempt(std::uint32_t lo) {
    const std::uint32_t op = lower_major(lo);
    if (op == 0x40 && (lo & 0x3Cu) == 0x3Cu) {
        const unsigned index = ((lo >> 6) & 31u) * 4u + (lo & 3u);
        return index == 0x3E || index == 0x68 || index == 0x69;
    }
    switch (op) {
    case 0x04:  // ILW does not incur branch VI delay
    case 0x10: case 0x12: case 0x13: case 0x14: case 0x16: case 0x17: case 0x18: case 0x1A: case 0x1B: case 0x1C: case 0x21: case 0x25: return true;
    default: return false;
    }
}
inline unsigned vi_written_reg(std::uint32_t lo, std::uint32_t hi) {
    if (hi & 0x80000000u) return 0;
    const unsigned dest = (lo >> 21) & 15u, it = (lo >> 16) & 15u, is = (lo >> 11) & 15u, id = (lo >> 6) & 15u;
    if ((lo >> 25) == 0x40u) {
        const unsigned funct = lo & 63u;
        if (funct < 0x3C) return funct == 0x32 ? it : (funct == 0x30 || funct == 0x31 || funct == 0x34 || funct == 0x35) ? id : 0;
        switch (((lo >> 6) & 31u) * 4u + (funct & 3u)) {
        case 0x34: case 0x36: return is;
        case 0x35: case 0x37: case 0x3C: case 0x68: case 0x69: return it;
        case 0x3E: return dest ? it : 0;
        default: return 0;
        }
    }
    switch (lo >> 25) {
    case 0x04: return dest ? it : 0;
    case 0x08: case 0x09: case 0x10: case 0x12: case 0x13: case 0x14: case 0x16: case 0x17: case 0x18: case 0x1A: case 0x1B: case 0x1C: case 0x21: case 0x25: return it;
    case 0x11: case 0x15: case 0x19: return 1u;
    default: return 0;
    }
}
inline bool is_branch(std::uint32_t lo) {
    const std::uint32_t op = lower_major(lo);
    return op == 0x20 || op == 0x21 || op == 0x24 || op == 0x25 || (op >= 0x28 && op <= 0x2F && op != 0x2A && op != 0x2B);
}
// A branch whose delay slot holds another branch: the compiled and the Wasm code leave it to the interpreter (upstream c243416).
inline bool branch_in_delay_slot(const std::uint8_t *code, std::uint32_t mask, std::uint32_t pc) {
    std::uint32_t lo, hi, next_lo, next_hi;
    std::memcpy(&lo, code + (pc & mask), 4);
    std::memcpy(&hi, code + ((pc + 4u) & mask), 4);
    std::memcpy(&next_lo, code + ((pc + 8u) & mask), 4);
    std::memcpy(&next_hi, code + ((pc + 12u) & mask), 4);
    return !(hi & 0x80000000u) && is_branch(lo) && !(next_hi & 0x80000000u) && is_branch(next_lo);
}
inline bool is_jump_register(std::uint32_t lo) { return lower_major(lo) == 0x24 || lower_major(lo) == 0x25; }
inline bool is_unconditional(std::uint32_t lo) { return lower_major(lo) == 0x20 || lower_major(lo) == 0x21; }
inline bool links(std::uint32_t lo) { return lower_major(lo) == 0x21 || lower_major(lo) == 0x25; }
inline std::uint32_t branch_target(std::uint32_t lo, std::uint32_t pc, std::uint32_t mask) {
    const std::int32_t imm11 = static_cast<std::int32_t>(lo << 21) >> 21;
    return (pc + 8u + static_cast<std::uint32_t>(imm11) * 8u) & mask;
}

inline std::vector<std::uint32_t> reachable(const std::uint8_t *code, std::uint32_t mask, std::uint32_t entry) {
    // VU0 has 512 instruction pairs. A bitmap both
    // suppresses repeats during the walk and produces canonical PC order.
    assert(mask == 4095u);
    std::array<std::uint64_t, 8> seen{};
    std::vector<std::uint32_t> work;
    std::uint32_t count = 0;
    std::uint32_t pc = entry & mask;
    for (;;) {
        int stop_after = -1;
        for (int guard = 0; guard < 4096; ++guard) {
            auto &word = seen[pc >> 9];
            const auto bit = std::uint64_t{1} << ((pc >> 3) & 63u);
            if (word & bit) break;
            word |= bit;
            ++count;
            if (stop_after == 0) break;
            if (stop_after > 0) --stop_after;
            std::uint32_t lo, hi;
            std::memcpy(&lo, code + pc, 4);
            std::memcpy(&hi, code + pc + 4, 4);
            if (hi & 0x40000000u) stop_after = 0;
            if (!(hi & 0x80000000u) && is_branch(lo)) {
                if (!is_jump_register(lo)) work.push_back(branch_target(lo, pc, mask));
                if (links(lo)) work.push_back((pc + 16u) & mask);
                if (is_unconditional(lo) || is_jump_register(lo)) stop_after = 0;
            }
            pc = (pc + 8u) & mask;
        }
        if (work.empty()) break;
        pc = work.back();
        work.pop_back();
    }
    std::vector<std::uint32_t> sorted;
    sorted.reserve(count);
    for (std::uint32_t word = 0; word <= (mask >> 9); ++word) {
        for (auto bits = seen[word]; bits; bits &= bits - 1)
            sorted.push_back((word << 9) | (std::countr_zero(bits) << 3) | (entry & 7u));
    }
    return sorted;
}

inline std::uint32_t q_unit_latency(std::uint32_t lo, std::uint32_t hi) {
    if ((hi & 0x80000000u) || lower_major(lo) != 0x40 || (lo & 0x3Cu) != 0x3Cu) return 0;
    const unsigned index = ((lo >> 6) & 31u) * 4u + (lo & 3u);
    return index == 0x38 || index == 0x39 ? 7u : index == 0x3A ? 13u : 0u;
}

inline bool waits_q(std::uint32_t lo, std::uint32_t hi) {
    return !(hi & 0x80000000u) && lower_major(lo) == 0x40 && (lo & 0x3Fu) == 0x3Fu && ((lo >> 6) & 31u) == 0x0Eu;
}

// What an instruction pair reads and writes that the pipeline can still be busy with: the vector lanes it needs and the ones
// it writes (register * 4 + lane), the integer registers it reads and the one an ILW loads, and the divide unit (a WAITQ or
// a new divide waits for the quotient of the last one, q_set is the latency of the divide it starts).
struct VfUse {
    std::uint8_t lanes_read[16] = {}, lanes_written[8] = {};
    std::uint8_t nr = 0, nw = 0, vi_load = 0, q_wait = 0, q_set = 0;
    std::uint16_t vi_reads = 0;
    void read_vi(unsigned r) { vi_reads = static_cast<std::uint16_t>(vi_reads | ((1u << (r & 15u)) & ~1u)); }
    void read(unsigned r, unsigned m) {
        if (r)
            for (unsigned lane = 0; lane < 4; ++lane)
                if (m & (8u >> lane)) lanes_read[nr++] = static_cast<std::uint8_t>(r * 4u + lane);
    }
    void write(unsigned r, unsigned m) {
        if (r)
            for (unsigned lane = 0; lane < 4; ++lane)
                if (m & (8u >> lane)) lanes_written[nw++] = static_cast<std::uint8_t>(r * 4u + lane);
    }
};

inline VfUse vf_use(std::uint32_t lo, std::uint32_t hi) {
    VfUse u;
    const unsigned dest = (hi >> 21) & 15u, ft = (hi >> 16) & 31u, fs = (hi >> 11) & 31u, fd = (hi >> 6) & 31u, bc = 8u >> (hi & 3u), funct = hi & 63u;
    if (funct < 0x3C) {
        if (funct < 0x1C) {
            u.read(fs, dest);
            u.read(ft, bc);
        } else if (funct < 0x28) {
            u.read(fs, dest);
        } else if (funct == 0x2E) {
            u.read(fs, 0xE);
            u.read(ft, 0xE);
        } else {
            u.read(fs, dest);
            u.read(ft, dest);
        }
        u.write(fd, funct == 0x2E ? 0xE : dest);
    } else {
        const unsigned index = ((hi >> 6) & 31u) * 4u + (funct & 3u);
        if (index < 0x10 || (index >= 0x18 && index < 0x1C)) {
            u.read(fs, dest);
            u.read(ft, bc);
        } else if (index < 0x18 || index == 0x1D) {
            u.read(fs, dest);
            u.write(ft, dest);
        } else if (index == 0x1F) {
            u.read(fs, 0xE);
            u.read(ft, 1);
        } else if (index < 0x28) {
            u.read(fs, dest);
        } else if (index == 0x2E) {
            u.read(fs, 0xE);
            u.read(ft, 0xE);
        } else if (index < 0x2F) {
            u.read(fs, dest);
            u.read(ft, dest);
        }
    }
    if (hi & 0x80000000u) return u;
    const unsigned ldest = (lo >> 21) & 15u, lft = (lo >> 16) & 31u, lfs = (lo >> 11) & 31u, fsf = 8u >> ((lo >> 21) & 3u), ftf = 8u >> ((lo >> 23) & 3u);
    const unsigned it = (lo >> 16) & 15u, is = (lo >> 11) & 15u, major = lower_major(lo);
    if (major == 0x00 || major == 0x08 || major == 0x09 || major == 0x18 || major == 0x1A || major == 0x1B || major == 0x24 || major == 0x25 || (major >= 0x2C && major <= 0x2F)) u.read_vi(is);
    if (major == 0x01) u.read_vi(it);
    if (major == 0x04 || major == 0x05 || major == 0x28 || major == 0x29) u.read_vi(is);
    if (major == 0x05 || major == 0x28 || major == 0x29) u.read_vi(it);
    if (major == 0x04) u.vi_load = it;
    if (major == 0x40 && (lo & 0x3Cu) != 0x3Cu) {
        const unsigned funct = lo & 0x3Fu;
        if (funct == 0x30 || funct == 0x31 || funct == 0x32 || funct == 0x34 || funct == 0x35) u.read_vi(is);
        if (funct == 0x30 || funct == 0x31 || funct == 0x34 || funct == 0x35) u.read_vi(it);
    }
    if (major == 0x40 && (lo & 0x3Cu) == 0x3Cu) {
        const unsigned index = ((lo >> 6) & 31u) * 4u + (lo & 3u);
        if (index == 0x34 || index == 0x36 || index == 0x3D || index == 0x3E || index == 0x3F) u.read_vi(is);
        if (index == 0x35 || index == 0x37 || index == 0x3F) u.read_vi(it);
        if (index == 0x3E) u.vi_load = it;
    }
    if (major == 0x00) u.write(lft, ldest);
    else if (major == 0x01) u.read(lfs, ldest);
    else if (major == 0x40 && (lo & 0x3Cu) == 0x3Cu) {
        const unsigned index = ((lo >> 6) & 31u) * 4u + (lo & 3u);
        switch (index) {
        case 0x30: u.read(lfs, ldest); u.write(lft, ldest); break;
        case 0x31: u.read(lfs, ((ldest >> 1) | (ldest << 3)) & 15u); u.write(lft, ldest); break;
        case 0x34: case 0x36: case 0x3D: case 0x40: case 0x41: u.write(lft, ldest); break;
        case 0x35: case 0x37: u.read(lfs, ldest); break;
        case 0x38: case 0x3A: u.read(lfs, fsf); u.read(lft, ftf); break;
        case 0x39: u.read(lft, ftf); break;
        case 0x3C: case 0x42: case 0x43: u.read(lfs, fsf); break;
        default: break;
        }
    }
    u.q_set = static_cast<std::uint8_t>(q_unit_latency(lo, hi));
    u.q_wait = u.q_set || waits_q(lo, hi);
    return u;
}

inline std::uint32_t issue(const VfUse &u, std::uint32_t cycle, const std::uint32_t (&ready)[32][4], const std::uint32_t (&vi_ready)[16]) {
    const std::uint32_t *lanes = &ready[0][0];
    for (unsigned i = 0; i < u.nr; ++i) cycle = std::max(cycle, lanes[u.lanes_read[i]]);
    for (unsigned m = u.vi_reads; m; m &= m - 1u) cycle = std::max(cycle, vi_ready[__builtin_ctz(m)]);
    return cycle;
}

inline void retire(const VfUse &u, std::uint32_t cycle, std::uint32_t (&ready)[32][4], std::uint32_t (&vi_ready)[16]) {
    std::uint32_t *lanes = &ready[0][0];
    for (unsigned i = 0; i < u.nw; ++i) lanes[u.lanes_written[i]] = cycle + 4u;
    if (u.vi_load) vi_ready[u.vi_load] = cycle + 4u;
}

// The cycle an instruction pair issues at when it may not before `cycle`. The interpreters count these cycles in
// FlagPipe::t: the pair waits for the registers it reads (and a WAITQ or divide for the last quotient, q_ready), so a
// result that was four cycles away when it was written can be read by the third instruction after it, or by the first.
inline std::uint32_t issue_cycle(const VfUse &u, std::uint32_t cycle, const std::uint32_t (&ready)[32][4], const std::uint32_t (&vi_ready)[16], std::uint32_t q_ready) {
    cycle = issue(u, cycle, ready, vi_ready);
    return u.q_wait ? std::max(cycle, q_ready) : cycle;
}

// The same bookkeeping done ahead of time for a compiled program, where the stall of every instruction is known. The state
// before an instruction is how many cycles are left until each result it could wait for is ready (vector lanes 0 to 127,
// integer registers 128 to 143, the quotient 144); the stall is the longest of those minus the cycle the instruction gets
// anyway. Where two paths reach an instruction with different states and the stalls differ, the compiled program keeps the
// index of the state it is in (`tracked`).
constexpr unsigned kPipeVi = 128, kPipeQ = 144, kPipeSize = 145;
using PipeState = std::array<std::uint8_t, kPipeSize>;

inline unsigned pipe_stall(const PipeState &s, const VfUse &u) {
    unsigned wait = 0;
    for (unsigned i = 0; i < u.nr; ++i) wait = std::max<unsigned>(wait, s[u.lanes_read[i]]);
    for (unsigned m = u.vi_reads; m; m &= m - 1u) wait = std::max<unsigned>(wait, s[kPipeVi + static_cast<unsigned>(__builtin_ctz(m))]);
    if (u.q_wait) wait = std::max<unsigned>(wait, s[kPipeQ]);
    return wait ? wait - 1u : 0u;
}

inline PipeState pipe_step(const PipeState &s, const VfUse &u, unsigned stall) {
    PipeState o;
    for (unsigned i = 0; i < kPipeSize; ++i) o[i] = s[i] > stall + 1u ? static_cast<std::uint8_t>(s[i] - stall - 1u) : 0;
    for (unsigned i = 0; i < u.nw; ++i) o[u.lanes_written[i]] = 4;
    if (u.vi_load) o[kPipeVi + u.vi_load] = 4;
    if (u.q_set) o[kPipeQ] = u.q_set;
    return o;
}

struct StallPlan {
    struct Edge {
        std::uint32_t from, to;
        std::vector<std::uint8_t> next;  // the state index at `to` for each state index at `from`
    };
    bool ok = true;                                    // false: more paths than the plan keeps apart
    bool any_tracked = false;
    unsigned start = 0;                                // the state index at the entry
    std::vector<std::uint8_t> stall;                   // by pc / 8: the stall, for the instructions every path agrees on
    std::vector<std::uint8_t> tracked;                 // by pc / 8: the stall depends on the path
    std::vector<std::vector<std::uint8_t>> by_state;   // by pc / 8, tracked ones: the stall in each state
    std::vector<Edge> edges;                           // the edges into tracked instructions

    const Edge *edge(std::uint32_t from, std::uint32_t to) const {
        for (const Edge &e : edges)
            if (e.from == from && e.to == to) return &e;
        return nullptr;
    }
};

// `jump_targets` (VU0 programs compiled with their subroutines, vurecomp_gen.cpp): where a jump through a register (JR, JALR) can go
// from its delay slot. Without it such a jump leaves the program.
inline StallPlan stall_plan(const std::uint8_t *code, std::uint32_t mask, const std::vector<std::uint32_t> &pcs, std::uint32_t entry,
                            const std::vector<std::uint32_t> *jump_targets = nullptr) {
    constexpr std::size_t kMaxStates = 24, kMaxSteps = 200000;
    const std::size_t slots = (mask + 1u) / 8u;
    StallPlan plan;
    plan.stall.assign(slots, 0);
    plan.tracked.assign(slots, 0);
    plan.by_state.resize(slots);
    entry &= mask;
    std::vector<VfUse> use(slots);
    std::vector<std::uint32_t> lower(slots, 0), upper(slots, 0);
    std::vector<std::uint8_t> in(slots, 0), direct(slots, 0);
    for (std::uint32_t pc : pcs) {
        const std::size_t at = pc >> 3;
        std::memcpy(&lower[at], code + pc, 4);
        std::memcpy(&upper[at], code + pc + 4, 4);
        use[at] = vf_use(lower[at], upper[at]);
        in[at] = 1;
    }
    direct[entry >> 3] = 1;
    std::vector<std::uint32_t> dynamic;
    if (jump_targets)
        for (std::uint32_t t : *jump_targets)
            if (in[(t & mask) >> 3]) {
                dynamic.push_back(t & mask);
                direct[(t & mask) >> 3] = 1;
            }
    for (std::uint32_t pc : pcs) {
        const std::size_t at = pc >> 3;
        if (!(upper[at] & 0x80000000u) && is_branch(lower[at]) && !is_jump_register(lower[at])) direct[(branch_target(lower[at], pc, mask) & mask) >> 3] = 1;
    }
    // What can follow an instruction: its neighbour, and when the one before it is a branch (it is a delay slot) the branch
    // target; when that one ends the program or jumps through a register, nothing. An instruction that is also a jump
    // target or the entry can be reached without that branch having run, so the neighbour stays possible for it.
    struct Next {
        std::uint32_t pc[2];
        unsigned n = 0;
        const std::vector<std::uint32_t> *more = nullptr;
        unsigned size() const { return n + (more ? static_cast<unsigned>(more->size()) : 0u); }
        std::uint32_t at(unsigned k) const { return k < n ? pc[k] : (*more)[k - n]; }
    };
    const auto successors = [&](std::uint32_t pc) {
        Next s;
        const std::uint32_t prev = (pc - 8u) & mask, after = (pc + 8u) & mask;
        const std::size_t p = prev >> 3;
        bool slot = false, continues = true;
        if (in[p]) {
            const bool lower_op = !(upper[p] & 0x80000000u);
            if (upper[p] & 0x40000000u || (lower_op && is_jump_register(lower[p]))) {
                slot = true;
                continues = false;
                if (!(upper[p] & 0x40000000u) && !dynamic.empty()) s.more = &dynamic;
            } else if (lower_op && is_branch(lower[p])) {
                slot = true;
                continues = !is_unconditional(lower[p]);
                const std::uint32_t target = branch_target(lower[p], prev, mask) & mask;
                if (in[target >> 3]) s.pc[s.n++] = target;
            }
        }
        if ((continues || (slot && direct[pc >> 3])) && in[after >> 3] && !(s.n && s.pc[0] == after)) s.pc[s.n++] = after;
        return s;
    };
    // Which entries of the state can still make an instruction wait: the vector lanes and integer registers it or the two
    // after it read (an entry is at most 4 and loses one per instruction), the quotient when a WAITQ or divide follows
    // within 12 instructions (it is at most 13).
    struct Need {
        std::uint64_t w[3] = {};
        bool test(unsigned i) const { return (w[i >> 6] >> (i & 63u)) & 1u; }
        void set(unsigned i) { w[i >> 6] |= 1ull << (i & 63u); }
        void merge(const Need &o) {
            for (int i = 0; i < 3; ++i) w[i] |= o.w[i];
        }
    };
    std::vector<Need> reads(slots), near1(slots), near2(slots);
    std::vector<std::uint8_t> q_distance(slots, 255);
    for (std::uint32_t pc : pcs) {
        const std::size_t at = pc >> 3;
        const VfUse &u = use[at];
        for (unsigned i = 0; i < u.nr; ++i) reads[at].set(u.lanes_read[i]);
        for (unsigned m = u.vi_reads; m; m &= m - 1u) reads[at].set(kPipeVi + static_cast<unsigned>(__builtin_ctz(m)));
        if (u.q_wait) q_distance[at] = 0;
    }
    for (int round = 0; round < 2; ++round) {
        std::vector<Need> &from = round ? near1 : reads, &to = round ? near2 : near1;
        for (std::uint32_t pc : pcs) {
            const std::size_t at = pc >> 3;
            to[at] = reads[at];
            const Next s = successors(pc);
            for (unsigned k = 0; k < s.size(); ++k) to[at].merge(from[s.at(k) >> 3]);
        }
    }
    for (int round = 0; round < 12; ++round)
        for (std::uint32_t pc : pcs) {
            const Next s = successors(pc);
            for (unsigned k = 0; k < s.size(); ++k) q_distance[pc >> 3] = static_cast<std::uint8_t>(std::min<unsigned>(q_distance[pc >> 3], q_distance[s.at(k) >> 3] + 1u));
        }
    const auto canonical = [&](PipeState s, std::uint32_t pc) {
        for (unsigned i = 0; i < kPipeQ; ++i)
            if (!near2[pc >> 3].test(i)) s[i] = 0;
        if (q_distance[pc >> 3] > 11) s[kPipeQ] = 0;
        return s;
    };
    std::vector<std::vector<PipeState>> states(slots);
    std::vector<std::size_t> done(slots, 0);
    std::vector<std::uint32_t> work;
    const auto reach = [&](std::uint32_t pc, const PipeState &raw) {
        const PipeState s = canonical(raw, pc);
        std::vector<PipeState> &v = states[pc >> 3];
        for (const PipeState &known : v)
            if (known == s) return;
        if (v.size() >= kMaxStates) {
            plan.ok = false;
            return;
        }
        v.push_back(s);
        work.push_back(pc);
    };
    reach(entry, PipeState{});
    for (std::size_t steps = 0; !work.empty() && plan.ok; ++steps) {
        if (steps > kMaxSteps) {
            plan.ok = false;
            break;
        }
        const std::uint32_t pc = work.back();
        work.pop_back();
        const std::size_t at = pc >> 3;
        const Next s = successors(pc);
        for (; done[at] < states[at].size(); ++done[at]) {
            const PipeState now = states[at][done[at]];
            const PipeState after = pipe_step(now, use[at], pipe_stall(now, use[at]));
            for (unsigned k = 0; k < s.size(); ++k) reach(s.at(k), after);
        }
    }
    if (!plan.ok) return plan;
    for (std::uint32_t pc : pcs) {
        const std::size_t at = pc >> 3;
        const std::vector<PipeState> &v = states[at];
        if (v.empty()) continue;
        std::vector<std::uint8_t> stalls;
        for (const PipeState &s : v) stalls.push_back(static_cast<std::uint8_t>(pipe_stall(s, use[at])));
        plan.stall[at] = stalls[0];
        if (v.size() > 1) {
            plan.tracked[at] = 1;
            plan.any_tracked = true;
            plan.by_state[at] = stalls;
        }
        const Next s = successors(pc);
        for (unsigned k = 0; k < s.size(); ++k) {
            const std::vector<PipeState> &target = states[s.at(k) >> 3];
            if (target.size() < 2) continue;
            StallPlan::Edge e{pc, s.at(k), {}};
            for (std::size_t i = 0; i < v.size(); ++i) {
                const PipeState after = canonical(pipe_step(v[i], use[at], stalls[i]), s.at(k));
                std::size_t found = 0;
                while (found < target.size() && !(target[found] == after)) ++found;
                if (found == target.size()) return plan.ok = false, plan;
                e.next.push_back(static_cast<std::uint8_t>(found));
            }
            plan.edges.push_back(std::move(e));
        }
    }
    for (std::size_t i = 0; i < states[entry >> 3].size(); ++i)
        if (states[entry >> 3][i] == PipeState{}) plan.start = static_cast<unsigned>(i);
    return plan;
}

inline bool reads_q(std::uint32_t hi) {
    const unsigned funct = hi & 63u, op = funct < 0x3C ? funct : ((hi >> 6) & 31u) * 4u + (funct & 3u);
    return op == 0x1C || op == 0x20 || op == 0x21 || op == 0x24 || op == 0x25;
}

enum QRead : std::uint8_t { kQDynamic, kQNew, kQOld };

// One-based links encode every VU0 source PC, including zero.
// Prepending in source order gives the reverse branch order
// formerly obtained by pushing the ascending list onto a LIFO stack.
class QBranchIndex {
    static constexpr unsigned capacity=512;
    std::array<std::uint16_t,capacity> heads_{}, next_;
public:
    struct Cursor {
        const std::uint16_t *next{};
        std::uint32_t mask{};
        std::uint16_t link{};
        explicit operator bool() const { return link!=0; }
        std::uint32_t pop() {
            const auto slot=(std::uint32_t(link)*8u)&mask;
            link=next[link-1];
            return slot;
        }
    };
    void rebuild(const std::uint8_t *code,std::uint32_t mask) {
        assert(mask == 4095u);
        heads_.fill(0);
        for(std::uint32_t at=0; at<=mask; at+=8) {
            std::uint32_t lo,hi;
            std::memcpy(&lo,code+at,4);
            std::memcpy(&hi,code+at+4,4);
            if((hi&0x80000000u) || !is_branch(lo) || is_jump_register(lo)) continue;
            auto &head=heads_[branch_target(lo,at,mask)>>3];
            const auto index=at>>3;
            next_[index]=head;
            head=static_cast<std::uint16_t>(index+1);
        }
    }
    Cursor reverse(std::uint32_t at,std::uint32_t mask) const {
        return {next_.data(),mask,heads_[(at&mask)>>3]};
    }
};

template<class Branches>
inline QRead q_read_kind_with_branches(const std::uint8_t *code, std::uint32_t mask, std::uint32_t pc, Branches branches) {
    const auto load = [&](std::uint32_t a, std::uint32_t &lo, std::uint32_t &hi) {
        std::memcpy(&lo, code + (a & mask), 4);
        std::memcpy(&hi, code + (a & mask) + 4, 4);
    };
    {
        std::uint32_t lo, hi;
        load(pc, lo, hi);
        if (waits_q(lo, hi) || q_unit_latency(lo, hi)) return kQNew;
    }
    const auto &jumps=branches();
    struct Frame {
        std::uint32_t pc{};
        decltype(jumps.reverse(pc,mask)) incoming{};
        bool fallthrough{};
    };
    // At depth 16 the original traversal stops before expanding, even
    // for a cycle. Keep one path and lazy predecessor cursors instead of
    // allocating copies of the path for every pending branch.
    std::array<Frame,16> path;
    unsigned depth=1;
    path[0].pc=pc&mask;
    const auto complete = [&](std::uint32_t latency) {
        const auto div=path[depth-1].pc;
        std::uint32_t ready[32][4]={}, vi_ready[16]={}, cycle=0;
        const auto step=[&](std::uint32_t at) {
            std::uint32_t lo,hi;
            load(at,lo,hi);
            const auto u=vf_use(lo,hi);
            cycle=issue(u,cycle+1u,ready,vi_ready);
            retire(u,cycle,ready,vi_ready);
        };
        for(unsigned k=3;k;--k)step(div-8u*k);
        step(div);
        const auto issued=cycle;
        for(unsigned i=depth-1;i;--i)step(path[i-1].pc);
        return cycle>=issued+latency;
    };
    bool any_new=false,any_old=false,enter=true;
    unsigned budget=4096;
    while(depth) {
        auto &frame=path[depth-1];
        const auto at=frame.pc;
        if(enter) {
            if(!--budget)return kQDynamic;
            std::uint32_t lo,hi;
            if(depth>1) {
                load(at,lo,hi);
                if(const auto latency=q_unit_latency(lo,hi)) {
                    (complete(latency)?any_new:any_old)=true;
                    --depth;enter=false;continue;
                }
                if(waits_q(lo,hi) || depth==path.size()) {
                    any_new=true;
                    --depth;enter=false;continue;
                }
            }
            load(at-16u,lo,hi);
            const bool jumped=!(hi&0x80000000u) && is_branch(lo) &&
                              (is_unconditional(lo) || is_jump_register(lo));
            frame.fallthrough=!jumped && !(hi&0x40000000u);
            frame.incoming=jumps.reverse(at,mask);
            if(!frame.fallthrough && !frame.incoming)any_new=true;
            if(any_new && any_old)return kQDynamic;
        }
        enter=true;
        if(frame.incoming)path[depth++].pc=frame.incoming.pop();
        else if(frame.fallthrough) {
            frame.fallthrough=false;
            path[depth++].pc=(at-8u)&mask;
        } else {
            --depth;enter=false;
        }
    }
    return any_old ? kQOld : kQNew;
}

inline QRead q_read_kind(const std::uint8_t *code,std::uint32_t mask,std::uint32_t pc) {
    QBranchIndex index;
    return q_read_kind_with_branches(code,mask,pc,[&]() -> const QBranchIndex & {
        index.rebuild(code,mask);
        return index;
    });
}

inline std::uint64_t program_key(const std::uint8_t *code, const std::vector<std::uint32_t> &pcs, std::uint32_t entry) {
    std::uint64_t h = 0xCBF29CE484222325ull ^ entry;
    const auto mix = [&](std::uint32_t v) {
        for (int i = 0; i < 4; ++i) {
            h ^= (v >> (i * 8)) & 0xFFu;
            h *= 0x100000001B3ull;
        }
    };
    for (std::uint32_t pc : pcs) {
        std::uint32_t lo, hi;
        std::memcpy(&lo, code + pc, 4);
        std::memcpy(&hi, code + pc + 4, 4);
        mix(pc);
        mix(lo);
        mix(hi);
    }
    return h;
}

}

namespace ps2::vuops {

typedef std::uint32_t v4u __attribute__((vector_size(16)));

PS2_VU_INLINE v4u vload(const Reg128 &r) {
    v4u v;
    std::memcpy(&v, &r, 16);
    return v;
}
PS2_VU_INLINE void vstore(Reg128 &r, v4u v) { std::memcpy(&r, &v, 16); }
PS2_VU_INLINE v4u vload_ptr(const void *p) {
    v4u v;
    std::memcpy(&v, p, 16);
    return v;
}
PS2_VU_INLINE v4u vsplat(std::uint32_t x) { return v4u{x, x, x, x}; }
PS2_VU_INLINE v4u vsel(v4u old, v4u now, v4u mask) { return (now & mask) | (old & ~mask); }
PS2_VU_INLINE void flags(Vu0Regs &r, const Reg128 &v, unsigned dest) {
    vu::macro_flags(r, v, dest);
}

using vu::clip_value;

// The MAC, status and clip flags an instruction sets can be read four cycles later, and `t` counts cycles, not instructions:
// it is the cycle the current pair issued at, after the stalls of ps2::vu::issue_cycle (or of the compiled program's plan).
struct FlagPipe {
    std::uint32_t t = 16;
    std::uint32_t mac_ts[8] = {}, mac_v[8] = {}, status_v[8] = {}, clip_ts[8] = {}, clip_v[8] = {};
    unsigned mh = 0, ch = 0;
    std::uint32_t q_value = 0, q_ready = 0;
    bool q_pending = false;

    PS2_VU_INLINE std::uint32_t begin_q(Vu0Regs &r) {
        flush_q(r);
        return r.q;
    }
    PS2_VU_INLINE void end_q(Vu0Regs &r, std::uint32_t before, std::uint32_t latency) {
        q_value = r.q;
        r.q = before;
        q_ready = t + latency;
        q_pending = true;
    }
    PS2_VU_INLINE void sync_q(Vu0Regs &r) {
        if (q_pending && t >= q_ready) flush_q(r);
    }
    PS2_VU_INLINE void flush_q(Vu0Regs &r) {
        if (!q_pending) return;
        r.q = q_value;
        q_pending = false;
    }

    void start(const Vu0Regs &r) {
        for (int i = 0; i < 8; ++i) {
            mac_ts[i] = clip_ts[i] = 0;
            mac_v[i] = r.mac;
            status_v[i] = r.status;
            clip_v[i] = r.clip;
        }
    }
    PS2_VU_INLINE void set_mac(std::uint32_t mac, std::uint32_t status) {
        const unsigned i = mh++ & 7u;
        mac_ts[i] = t;
        mac_v[i] = mac;
        status_v[i] = status;
    }
    PS2_VU_INLINE void set_clip(std::uint32_t clip, std::uint32_t at) {
        const unsigned i = ch++ & 7u;
        clip_ts[i] = at;
        clip_v[i] = clip;
    }
    PS2_VU_INLINE void force_mac(std::uint32_t mac, std::uint32_t status) {
        set_mac(mac, status);
        mac_ts[(mh - 1) & 7u] = t - 4u;
    }
    PS2_VU_INLINE unsigned mac_slot() const {
        for (unsigned k = 1; k <= 8; ++k) {
            const unsigned i = (mh - k) & 7u;
            if (mac_ts[i] + 4u <= t) return i;
        }
        return (mh - 8) & 7u;
    }
    PS2_VU_INLINE std::uint32_t mac() const { return mac_v[mac_slot()]; }
    PS2_VU_INLINE std::uint32_t status() const { return status_v[mac_slot()]; }
    // The low four bits of the status (zero, sign, underflow, overflow): FSAND with a mask inside them.
    PS2_VU_INLINE std::uint32_t status_low() const { return status() & 0xFu; }
    PS2_VU_INLINE std::uint32_t clip() const {
        for (unsigned k = 1; k <= 8; ++k) {
            const unsigned i = (ch - k) & 7u;
            if (clip_ts[i] + 4u <= t) return clip_v[i];
        }
        return clip_v[(ch - 8) & 7u];
    }
};

PS2_VU_INLINE std::uint8_t *qword(std::uint8_t *mem, std::uint32_t index) { return mem + (index & 255u) * 16u; }
PS2_VU_INLINE void set_vi(Vu0Regs &r, unsigned i, std::uint32_t v) {
    if (i) r.vi[i] = static_cast<std::uint16_t>(v);
}

}
