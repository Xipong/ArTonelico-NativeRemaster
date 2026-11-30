"""Synthetic VU0 instruction and initialized-state fixtures for differential tests."""

CASES_H = r'''
#pragma once
#include "ps2/vu_ops.hpp"
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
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

// Small exact values exercise arithmetic and pipeline ordering.
constexpr std::uint32_t kPool[12] = {0x00000000, 0x80000000, 0x3F800000, 0xBF800000, 0x40000000, 0xC0000000, 0x3F000000, 0xBF000000,
                                     0x40800000, 0xC0800000, 0x3E800000, 0x3F800000};
// Later initial states also cover denormals, signed zero, saturation and exponent boundaries.
constexpr unsigned kClassic = 150, kRunStep = 100000;
constexpr std::uint32_t kEdge[] = {0x00000000, 0x80000000, 0x3F800000, 0xBF800000, 0x00000001, 0x80000001, 0x007FFFFF, 0x807FFFFF, 0x00800000, 0x80800000,
                                   0x00800001, 0x80800001, 0x00FFFFFF, 0x7F7FFFFF, 0xFF7FFFFF, 0x7F800000, 0xFF800000, 0x7FC00000, 0xFFFFFFFF, 0x7FFFFFFF,
                                   0x7F800001, 0x3F7FFFFF, 0xBF7FFFFF, 0x3F800001, 0x3F000000, 0x40000000, 0x1F800000, 0x9F800000, 0x20000000, 0x5F800000,
                                   0xDF800000, 0x5F000000, 0x1FFFFFFF, 0x00000005, 0x3EFFFFFF, 0x01000000, 0x7E800000, 0x7F000000, 0x00400000, 0x80400000,
                                   0x34000000, 0x4B000000, 0xC0400000, 0x00800002, 0x3FC00000, 0x3F400000, 0x1F000000, 0x60000000, 0x00C00000, 0x3FFFFFFF};
constexpr unsigned kEdges = sizeof kEdge / sizeof kEdge[0];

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

// A random microprogram: straight runs, forward branches and counted loops (with a counter in vi14), a lot of FMAC
// results, integer loads and flag readers close together, and an E bit at the end.
inline std::vector<Pair> random_program(unsigned seed) {
    std::mt19937 g(seed * 2654435761u + 12345u);
    const auto R = [&](unsigned n) { return static_cast<unsigned>(g() % n); };
    const auto upper = [&]() -> Word {
        const unsigned c = R(100), dest = 1 + R(15), fd = R(7), fs = R(7), ft = R(7), bc = R(4);
        if (c < 16) return kUnop;
        if (c < 46) {
            static const unsigned f[] = {0x28, 0x2C, 0x2A, 0x28, 0x2C};
            return fmac(f[R(5)], dest, fd, fs, ft);
        }
        if (c < 58) {
            static const unsigned f[] = {0x00, 0x04, 0x08, 0x0C, 0x18};
            return fmac(f[R(5)] + bc, dest, fd, fs, ft);
        }
        if (c < 66) return fmac(R(2) ? 0x29 : 0x2D, dest, fd, fs, ft);
        if (c < 74) {
            static const unsigned f[] = {0x28, 0x2A, 0x29, 0x2D, 0x2C};
            return special(f[R(5)], dest, ft, fs);
        }
        if (c < 78) {
            static const unsigned f[] = {0x1D, 0x10, 0x14};
            return special(f[R(3)], dest, ft, fs);
        }
        if (c < 90) return clip(fs, ft);
        if (c < 93) return R(2) ? special(0x2E, 0xE, ft, fs) : fmac(0x2E, 0xE, fd, fs, ft);
        static const unsigned f[] = {0x1E, 0x22, 0x26, 0x23};
        return fmac(f[R(4)], dest, fd, fs, ft);
    };
    const auto lower = [&]() -> Word {
        const unsigned c = R(100), dest = 1 + R(15), v = 1 + R(6), w = 1 + R(6), res = 7 + R(7), f = R(7), f2 = R(7);
        if (c < 20) return kLnop;
        if (c < 28) return R(2) ? lq(dest, f, 0, R(40)) : sq(dest, f, 0, R(40));
        if (c < 36) {
            switch (R(5)) {
            case 0: return lower_special(0x30, dest, f, f2);
            case 1: return lower_special(0x31, dest, f, f2);
            case 2: return lower_special(0x3D, dest, f, v);
            case 3: return lower_special(0x3C, R(4), res, f);
            default: return lower_special(0x30, dest, f, f2);
            }
        }
        if (c < 48) {
            switch (R(6)) {
            case 0: return ialu(0x30, res, v, w);
            case 1: return ialu(0x31, res, v, w);
            case 2: return iaddi(v, w, static_cast<int>(R(32)) - 16);
            case 3: return iaddiu(v, w, R(200));
            case 4: return ialu(0x34, res, v, w);
            default: return ialu(0x35, res, v, w);
            }
        }
        if (c < 68) {
            switch (R(11)) {
            case 0: return fmflag(0x1A, res, v);
            case 1: return fmflag(0x18, res, v);
            case 2: return fmflag(0x1B, res, v);
            case 3: return fsflag(0x16, res, R(4096));
            case 4: return fsflag(0x14, res, R(4096));
            case 5: return fsflag(0x17, res, R(4096));
            case 6: return fcflag(0x12, R(1u << 24));
            case 7: return fcflag(0x10, R(1u << 24));
            case 8: return fcflag(0x13, R(1u << 24));
            default: return fcget(res);
            }
        }
        if (c < 74) return ilw(dest, res, 0, R(40));
        if (c < 88) {
            switch (R(4)) {
            case 0: return divide(R(4), f, R(4), f2);
            case 1: return root(R(4), f);
            case 2: return rsqrt(R(4), f, R(4), f2);
            default: return waitq();
            }
        }
        if (c < 90) return R(2) ? fcflag(0x11, R(1u << 24)) : fsflag(0x15, 0, R(4096));
        return kLnop;
    };
    const auto pair = [&]() -> Pair {
        Pair p = {lower(), upper()};
        if (R(40) == 0) {
            p[0] = kPool[g() % 12];  // a loaded I constant in place of the lower instruction
            p[1] |= kLoi;
        }
        return p;
    };
    std::vector<Pair> p;
    for (unsigned i = 0, n = 2 + R(3); i < n; ++i) p.push_back({iaddiu(1 + R(6), 0, R(30)), kUnop});
    for (unsigned segments = 3 + R(4); segments--;) {
        const unsigned kind = R(10);
        if (kind < 5) {
            for (unsigned i = 0, n = 3 + R(6); i < n; ++i) p.push_back(pair());
        } else if (kind < 8) {
            static const unsigned ops[] = {0x28, 0x29, 0x2C, 0x2D, 0x2E, 0x2F, 0x20};
            const unsigned skip = 1 + R(4), from = static_cast<unsigned>(p.size()) * 8u, to = from + (2 + skip) * 8u;
            p.push_back({branch(ops[R(7)], 1 + R(6), 1 + R(6), from, to), upper()});
            p.push_back(pair());
            for (unsigned i = 0; i < skip; ++i) p.push_back(pair());
        } else {
            p.push_back({iaddiu(14, 0, 1 + R(2)), upper()});
            const unsigned top = static_cast<unsigned>(p.size()) * 8u;
            for (unsigned i = 0, n = 3 + R(5); i < n; ++i) p.push_back(pair());
            p.push_back({iaddi(14, 14, -1), upper()});
            p.push_back({branch(0x29, 14, 0, static_cast<unsigned>(p.size()) * 8u, top), upper()});
            p.push_back(pair());
        }
    }
    // The program always reads the flags and the status at least once, so every flag instruction counts.
    p.push_back({fsflag(0x16, 13, 0xFFF), upper()});
    p.push_back({fcget(12), upper()});
    p.push_back({fmflag(0x1A, 11, 1), upper()});
    p.push_back(pair());
    p.back()[1] |= kEnd;
    p.push_back(pair());
    return p;
}

inline void random_init(ps2::Vu0Regs &r, std::uint8_t *mem, unsigned seed) {
    std::mt19937 g(seed * 40503u + 7u);
    std::memset(&r, 0, sizeof r);
    if (seed % kRunStep >= kClassic) {
        const auto pick = [&]() { return g() % 3 ? kEdge[g() % kEdges] : kPool[g() % 12]; };
        for (auto &q : r.vf)
            for (auto &x : q.w) x = pick();
        for (auto &x : r.acc.w) x = pick();
        r.vf[0] = {};
        r.vf[0].w[3] = 0x3F800000u;
        for (int i = 1; i < 16; ++i) r.vi[i] = static_cast<std::uint16_t>(g() % 8);
        r.q = pick();
        r.i = pick();
        r.p = pick();
        r.r = 0x3F800000u | (g() & 0x7FFFFFu);
        r.clip = g() & 0xFFFFFFu;
        r.status = g() & 0xFFFu;
        r.mac = g() & 0xFFFFu;
        for (int i = 0; i < 256 * 4; ++i) {
            const std::uint32_t x = pick();
            std::memcpy(mem + i * 4, &x, 4);
        }
        return;
    }
    for (auto &q : r.vf)
        for (auto &x : q.w) x = kPool[g() % 12];
    for (auto &x : r.acc.w) x = kPool[g() % 12];
    r.vf[0] = {};
    r.vf[0].w[3] = 0x3F800000u;
    for (int i = 1; i < 16; ++i) r.vi[i] = static_cast<std::uint16_t>(g() % 8);
    r.q = kPool[g() % 12];
    r.i = kPool[g() % 12];
    r.p = kPool[g() % 12];
    r.r = 0x3F800000u | (g() & 0x7FFFFFu);
    r.clip = g() & 0xFFFFFFu;
    r.status = g() & 0xFFFu;
    r.mac = g() & 0xFFFFu;
    for (int i = 0; i < 256 * 4; ++i) {
        const std::uint32_t x = kPool[g() % 12];
        std::memcpy(mem + i * 4, &x, 4);
    }
}

inline std::string describe(const ps2::Vu0Regs &r, const std::uint8_t *mem) {
    std::string s;
    char b[96];
    const auto line = [&](const char *name, std::uint32_t a, std::uint32_t c, std::uint32_t d, std::uint32_t e) {
        std::snprintf(b, sizeof b, "%s %08X %08X %08X %08X\n", name, a, c, d, e);
        s += b;
    };
    for (int i = 1; i < 32; ++i) {
        char n[8];
        std::snprintf(n, sizeof n, "vf%02d", i);
        line(n, r.vf[i].w[0], r.vf[i].w[1], r.vf[i].w[2], r.vf[i].w[3]);
    }
    line("acc", r.acc.w[0], r.acc.w[1], r.acc.w[2], r.acc.w[3]);
    for (int i = 1; i < 16; i += 4) line("vi", r.vi[i], r.vi[i + 1], r.vi[i + 2], i + 3 < 16 ? r.vi[i + 3] : 0);
    line("qpir", r.q, r.p, r.i, r.r);
    line("flags", r.mac, r.status, r.clip, 0);
    std::uint64_t h = 0xCBF29CE484222325ull;
    for (int i = 0; i < 4096; ++i) h = (h ^ mem[i]) * 0x100000001B3ull;
    line("mem", static_cast<std::uint32_t>(h), static_cast<std::uint32_t>(h >> 32), 0, 0);
    return s;
}

}
'''
