#pragma once
#include "ps2/cpu.hpp"
#include <array>
#include <cstdint>
#include <cstring>
#include <vector>

namespace tc {

using Word = std::uint32_t;
using Pair = std::array<Word, 2>;  // lower, upper
constexpr Word kUnop = 0x000002FF, kLnop = 0x8000033C, kEnd = 0x40000000, kLoi = 0x80000000;
constexpr Pair kNop = {kLnop, kUnop};
constexpr unsigned kAny = 0xFFFFFFFFu;

inline Word fmac(unsigned funct, unsigned dest, unsigned fd, unsigned fs, unsigned ft) { return (dest << 21) | (ft << 16) | (fs << 11) | (fd << 6) | funct; }
inline Word special(unsigned index, unsigned dest, unsigned ft, unsigned fs) { return (dest << 21) | (ft << 16) | (fs << 11) | ((index >> 2) << 6) | (0x3Cu | (index & 3u)); }
inline Word lower_special(unsigned index, unsigned dest, unsigned ft, unsigned fs) { return (0x40u << 25) | special(index, dest, ft, fs); }
inline Word add(unsigned fd, unsigned fs, unsigned ft) { return fmac(0x28, 15, fd, fs, ft); }
inline Word clip(unsigned fs, unsigned ft) { return special(0x1F, 14, ft, fs); }
inline Word fcget(unsigned it) { return (0x1Cu << 25) | (it << 16); }
inline Word fmflag(unsigned op, unsigned it, unsigned is) { return (op << 25) | (it << 16) | (is << 11); }
inline Word fsflag(unsigned op, unsigned it, unsigned imm12) { return (op << 25) | (it << 16) | ((imm12 & 0x800u) << 10) | (imm12 & 0x7FFu); }
inline Word fcflag(unsigned op, unsigned imm24) { return (op << 25) | (imm24 & 0xFFFFFFu); }
inline Word iaddiu(unsigned it, unsigned is, unsigned imm) { return (8u << 25) | (it << 16) | (is << 11) | ((imm & 0x7800u) << 10) | (imm & 0x7FFu); }
inline Word ilw(unsigned dest, unsigned it, unsigned is, unsigned imm) { return (4u << 25) | (dest << 21) | (it << 16) | (is << 11) | (imm & 0x7FFu); }
inline Word lq(unsigned dest, unsigned ft, unsigned is, unsigned imm) { return (dest << 21) | (ft << 16) | (is << 11) | (imm & 0x7FFu); }
inline Word sq(unsigned dest, unsigned fs, unsigned it, unsigned imm) { return (1u << 25) | (dest << 21) | (it << 16) | (fs << 11) | (imm & 0x7FFu); }
inline Word ialu(unsigned funct, unsigned id, unsigned is, unsigned it) { return (0x40u << 25) | (it << 16) | (is << 11) | (id << 6) | funct; }
inline Word iaddi(unsigned it, unsigned is, int imm5) { return (0x40u << 25) | (it << 16) | (is << 11) | ((static_cast<unsigned>(imm5) & 31u) << 6) | 0x32u; }
inline Word branch(unsigned op, unsigned is, unsigned it, unsigned from, unsigned to) { return (op << 25) | (is << 11) | (it << 16) | (((to - from - 8u) / 8u) & 0x7FFu); }
inline Word divide(unsigned fsf, unsigned fs, unsigned ftf, unsigned ft) { return (0x40u << 25) | (ftf << 23) | (fsf << 21) | (ft << 16) | (fs << 11) | (0xEu << 6) | 0x3C; }
inline Word root(unsigned ftf, unsigned ft) { return (0x40u << 25) | (ftf << 23) | (ft << 16) | (0xEu << 6) | 0x3D; }
inline Word rsqrt(unsigned fsf, unsigned fs, unsigned ftf, unsigned ft) { return (0x40u << 25) | (ftf << 23) | (fsf << 21) | (ft << 16) | (fs << 11) | (0xEu << 6) | 0x3E; }
inline Word waitq() { return (0x40u << 25) | (0xEu << 6) | 0x3F; }

inline void init(ps2::Vu0Regs &r, unsigned vi1) {
    std::memset(&r, 0, sizeof r);
    for (int i = 0; i < 32; ++i)
        for (int k = 0; k < 4; ++k) r.vf[i].w[k] = i == 2 ? 0xC0000000u : 0x40000000u;
    for (int k = 0; k < 4; ++k) r.vf[0].w[k] = k == 3 ? 0x3F800000u : 0u;
    r.clip = 0x2A;
    r.vi[1] = static_cast<std::uint16_t>(vi1);
}

struct Case {
    const char *name;
    std::vector<Pair> pairs;
    unsigned vi1, check, want;
    // The MAC and status flags the program leaves in the registers (kAny: not checked).
    unsigned mac = kAny, status = kAny;
};

inline std::vector<Pair> finish(std::vector<Pair> p) {
    p.back()[1] |= kEnd;
    p.push_back(kNop);
    return p;
}

// Registers: vf1 = {2, 2, 2, 2} against vf0.w = 1 gives the clip flags 0x15, which shift in behind the 0x2A the clip register
// starts with: FCGET (into vi2) reads 0x2A before the CLIP has taken effect and 0xA95 after it.
inline std::vector<Case> cases() {
    const Pair W = {kLnop, add(6, 3, 4)}, C = {kLnop, clip(1, 0)}, A = {kLnop, add(7, 6, 4)}, G = {fcget(2), kUnop};
    std::vector<Case> c;
    c.push_back({"gow2 shape: CLIP, a pair that waits for an FMAC result, a pair, FCGET reads the new flags", finish({W, C, A, kNop, G}), 0, 2, 0xA95});
    c.push_back({"no wait: FCGET three pairs after CLIP reads the old flags", finish({kNop, C, A, kNop, G}), 0, 2, 0x2A});
    c.push_back({"no wait: FCGET four pairs after CLIP reads the new flags", finish({kNop, C, kNop, kNop, kNop, G}), 0, 2, 0xA95});
    c.push_back({"a store of the FMAC result waits too", finish({W, C, {sq(15, 6, 0, 10), kUnop}, kNop, G}), 0, 2, 0xA95});
    c.push_back({"an integer register an ILW loads makes the reader wait", finish({{ilw(15, 3, 0, 4), kUnop}, C, {ialu(0x30, 4, 3, 3), kUnop}, kNop, G}), 0, 2, 0xA95});
    c.push_back({"an integer register nobody loads does not", finish({kNop, C, {ialu(0x30, 4, 3, 3), kUnop}, kNop, G}), 0, 2, 0x2A});
    c.push_back({"a WAITQ waits for the quotient", finish({{divide(3, 0, 3, 0), kUnop}, C, kNop, {waitq(), kUnop}, G}), 0, 2, 0xA95});
    c.push_back({"a divide waits for the previous one", finish({{divide(3, 0, 3, 0), kUnop}, C, {divide(3, 0, 3, 0), kUnop}, kNop, G}), 0, 2, 0xA95});
    c.push_back({"no WAITQ: FCGET three pairs after CLIP reads the old flags", finish({{divide(3, 0, 3, 0), kUnop}, C, kNop, kNop, G}), 0, 2, 0x2A});
    // The two paths into the CLIP differ in what is in flight: only the one that ran the ADD makes its reader wait.
    const std::vector<Pair> join = {{branch(0x28, 1, 0, 0, 24), kUnop}, kNop, W, C, A, kNop, G};
    c.push_back({"a join: the path with an ADD in flight waits", finish(join), 1, 2, 0xA95});
    c.push_back({"a join: the path without does not", finish(join), 0, 2, 0x2A});
    // Tekken 5: LOI 3 and MAXi vf3, vf0, I in one pair; the denormal 3 must come out as it went in (MTIR vi2, vf3.x reads 3).
    const Pair L3 = {3u, kUnop | kLoi}, M = {kLnop, fmac(0x1D, 15, 3, 0, 0)}, T = {lower_special(0x3C, 0, 2, 3), kUnop};
    c.push_back({"MAXi keeps a denormal operand", finish({L3, M, kNop, T}), 0, 2, 3});
    const Pair N = {kLnop, fmac(0x1F, 15, 3, 0, 0)};
    c.push_back({"MINIi keeps a denormal operand (vf0.x = 0 against 3: the smaller is 0)", finish({L3, N, kNop, T}), 0, 2, 0});
    // Upstream 701d64b (Metal Gear Solid 2 and 3): the clip flags arrive four cycles after CLIP with the cycles the vector unit
    // waits counted. vf1 = {2, 2, 2, 2} gives the clip flags 0x15, vf2 = {-2, -2, -2, -2} gives 0x2A (against vf0.w = 1).
    const Pair C1 = {kLnop, clip(1, 0)}, C2 = {kLnop, clip(2, 0)}, FIR = {lower_special(0x3D, 8, 5, 0), clip(1, 0)}, TIR = {lower_special(0x3C, 0, 4, 5), kUnop};
    // The shape of upstream's own test: an MTIR waits two cycles for the MFIR before it, so the FCGET after it sees both CLIPs.
    c.push_back({"an MTIR waits for an MFIR: the FCGET after it sees both CLIPs", finish({FIR, C2, TIR, G}), 0, 2, 0x56A});
    c.push_back({"no wait before it: the FCGET sees the first CLIP only", finish({C1, C2, kNop, kNop, G}), 0, 2, 0xA95});
    // Three CLIPs in a row and an FCGET four, five and six pairs later with no wait: each one sees one more.
    c.push_back({"three CLIPs, FCGET four pairs after the first: one CLIP", finish({C1, C2, C2, kNop, G}), 0, 2, 0xA95});
    c.push_back({"three CLIPs, FCGET five pairs after the first: two CLIPs", finish({C1, C2, C2, kNop, kNop, G}), 0, 2, 0x56A});
    c.push_back({"three CLIPs, FCGET six pairs after the first: three CLIPs", finish({C1, C2, C2, kNop, kNop, kNop, G}), 0, 2, 0xAAA});
    // FMOR and FSOR OR the flags into the register (they used to test for all ones). An ADD of -2 and -2 leaves MAC = 0xF0 and
    // status = 0x82 once its four cycles are over.
    const Pair S = {kLnop, add(6, 2, 2)};
    c.push_back({"FMOR ORs the MAC flags into the register", finish({S, kNop, kNop, kNop, kNop, {fmflag(0x1B, 2, 1), kUnop}}), 0x1200, 2, 0x12F0});
    c.push_back({"FSOR ORs the status flags into the register", finish({S, kNop, kNop, kNop, kNop, {fsflag(0x17, 2, 0x100), kUnop}}), 0, 2, 0x182});
    // FSSET (Metal Gear Solid 3, upstream b7371e8): the sticky bits it sets take effect after the upper instruction of its pair has
    // written its flags (the ADD gives MAC 0xF0 and the sign flag 0x02, and used to bring the sticky 0x80 back after the FSSET).
    c.push_back({"FSSET clears the sticky flags the upper instruction of its pair set", finish({{fsflag(0x15, 0, 0), add(6, 2, 2)}, kNop}), 0, 2, 0, 0xF0, 0x02});
    c.push_back({"FSSET sets sticky flags next to an upper instruction that wrote flags", finish({{fsflag(0x15, 0, 0x40), add(6, 2, 2)}, kNop}), 0, 2, 0, 0xF0, 0x42});
    // Champions of Norrath: 4-instruction SQI (vi2++) write chain before IBNE vi3, vi2 reads vi2 from 4 cycles back (4*k - 1 == 251).
    const std::vector<Pair> sqi4 = {
        {0x10010040u, kUnop},
        {0x10020000u, kUnop},
        {0x100310FBu, kUnop},
        {0x81E20B7Du, kUnop},
        {0x81E2137Du, kUnop},
        {0x81E21B7Du, kUnop},
        {0x52021FFCu, kUnop},
        {0x81E2237Du, kUnop},
        kNop,
    };
    c.push_back({"Champions of Norrath: 4-cycle SQI (vi2++) chain before IBNE", finish(sqi4), 0, 2, 256});
    return c;
}

}  // namespace tc
