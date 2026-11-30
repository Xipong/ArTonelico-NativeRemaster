#include "vu_micro.hpp"

#include "vif.hpp"
#include "hw.hpp"
#include "ps2/fpu.hpp"
#include "ps2/os.hpp"
#include "ps2/system.hpp"
#include "ps2/vu.hpp"
#include "ps2/vu_ops.hpp"

#include "ps2/state.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <utility>
#include <string>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

namespace ps2::vu {

namespace {

struct Unit {
    Vu0Regs *regs;
    std::uint8_t *code;
    std::uint8_t *data;
    std::uint32_t code_mask;
    std::uint32_t data_qwords;
    std::uint32_t tpc;
    vuops::FlagPipe *pipe = nullptr;
    // FSSET waits for the upper instruction of its pair: the sticky flags it
    // sets replace those of the status that instruction writes (Metal Gear
    // Solid 3 clears them next to an OPMSUB before testing its collision
    // triangles). Follows upstream b7371e8.
    std::int32_t fsset = -1;
};

std::uint64_t g_generation = 1;
std::uint64_t g_code_pages[8]{};
std::uint64_t g_full_code_change{};

// Reachability can only change if an instruction already reachable
// changes (including its edge and delay slot). Reference hazard scans
// still use the full unit generation; this only avoids key/cache rescans.
bool unchanged_code(std::uint64_t generation, std::uint32_t pages) {
    if (!generation || g_full_code_change > generation) return false;
    while (pages) {
        const unsigned page = std::countr_zero(pages);
        if (g_code_pages[page] > generation) return false;
        pages &= pages - 1;
    }
    return true;
}

struct QDelay {
    std::uint64_t generation = 0;
    std::uint32_t value = 0;
};

QDelay g_q_kind[512];
struct QBranches {
    std::uint64_t generation{};
    QBranchIndex index;
};
QBranches g_q_branches;

void read_q(const Unit &u, vuops::FlagPipe &pipe, Vu0Regs &r, std::uint32_t pc, std::uint32_t hi) {
    if (!pipe.q_pending || !reads_q(hi)) return;
    QDelay &d = g_q_kind[(pc & u.code_mask) >> 3];
    if (d.generation != g_generation) {
        const auto generation=g_generation;
        auto &branches=g_q_branches;
        d.value=q_read_kind_with_branches(u.code,u.code_mask,pc,[&]() -> const QBranchIndex & {
            if(branches.generation!=generation) {
                branches.index.rebuild(u.code,u.code_mask);
                branches.generation=generation;
            }
            return branches.index;
        });
        d.generation=generation;
    }
    if (d.value == kQNew) pipe.flush_q(r);
    else if (d.value == kQDynamic) pipe.sync_q(r);
}

std::uint64_t g_reported = 0;

Unit unit_of() {
    return Unit{&g_cpu.vu0, g_vu0_code, g_vu0_mem, 4095u, 256u, g_cpu.vu0.tpc};
}

struct UpperOut {
    int target = -1;
    Reg128 value{};
    unsigned dest = 0;
    bool flags = false;
    bool has_clip = false;
    std::uint32_t clip = 0;
};

constexpr int kAcc = 32;

std::uint32_t mac_flags(const Reg128 &v, unsigned dest) {
    std::uint32_t mac = 0;
    for (int i = 0; i < 4; ++i) {
        if (!(dest & (8u >> i))) continue;
        const std::uint32_t bit = 3u - static_cast<std::uint32_t>(i);
        const std::uint32_t x = v.w[i];
        if (!(x & 0x7F800000u)) mac |= 1u << bit;
        if (x & 0x80000000u) mac |= 1u << (bit + 4);
        if ((x & 0x7FFFFFFFu) == 0x7FFFFFFFu) mac |= 1u << (bit + 12);
    }
    return mac;
}

void set_flags(Vu0Regs &r, const Reg128 &v, unsigned dest) {
    const std::uint32_t mac = mac_flags(v, dest);
    r.mac = mac;
    std::uint32_t status = r.status & 0xFF0u;
    if (mac & 0x000Fu) status |= 0x1u;
    if (mac & 0x00F0u) status |= 0x2u;
    if (mac & 0x0F00u) status |= 0x4u;
    if (mac & 0xF000u) status |= 0x8u;
    status |= (status & 0xFu) << 6;
    r.status = (status & ~0x30u) | (r.status & 0x30u);
}

template <typename F>
UpperOut lanes(int target, unsigned dest, bool flags, F f) {
    UpperOut o;
    o.target = target;
    o.dest = dest;
    o.flags = flags;
    for (int i = 0; i < 4; ++i)
        if (dest & (8u >> i)) o.value.w[i] = f(i);
    return o;
}

UpperOut upper(Vu0Regs &r, std::uint32_t w) {
    const unsigned dest = (w >> 21) & 15u, ft = (w >> 16) & 31u, fs = (w >> 11) & 31u, fd = (w >> 6) & 31u, bc = w & 3u;
    const Reg128 s = r.vf[fs], t = r.vf[ft], acc = r.acc;
    const std::uint32_t b = t.w[bc];
    const unsigned funct = w & 63u;
    if (funct < 0x3C) {
        switch (funct) {
        case 0x00: case 0x01: case 0x02: case 0x03: return lanes(fd, dest, true, [&](int i) { return fp::add(s.w[i], b); });
        case 0x04: case 0x05: case 0x06: case 0x07: return lanes(fd, dest, true, [&](int i) { return fp::sub(s.w[i], b); });
        case 0x08: case 0x09: case 0x0A: case 0x0B: return lanes(fd, dest, true, [&](int i) { return fp::add(acc.w[i], fp::mul(s.w[i], b)); });
        case 0x0C: case 0x0D: case 0x0E: case 0x0F: return lanes(fd, dest, true, [&](int i) { return fp::sub(acc.w[i], fp::mul(s.w[i], b)); });
        case 0x10: case 0x11: case 0x12: case 0x13: return lanes(fd, dest, false, [&](int i) { return fp::max(s.w[i], b); });
        case 0x14: case 0x15: case 0x16: case 0x17: return lanes(fd, dest, false, [&](int i) { return fp::min(s.w[i], b); });
        case 0x18: case 0x19: case 0x1A: case 0x1B: return lanes(fd, dest, true, [&](int i) { return fp::mul(s.w[i], b); });
        case 0x1C: return lanes(fd, dest, true, [&](int i) { return fp::mul(s.w[i], r.q); });
        case 0x1D: return lanes(fd, dest, false, [&](int i) { return fp::max(s.w[i], r.i); });
        case 0x1E: return lanes(fd, dest, true, [&](int i) { return fp::mul(s.w[i], r.i); });
        case 0x1F: return lanes(fd, dest, false, [&](int i) { return fp::min(s.w[i], r.i); });
        case 0x20: return lanes(fd, dest, true, [&](int i) { return fp::add(s.w[i], r.q); });
        case 0x21: return lanes(fd, dest, true, [&](int i) { return fp::add(acc.w[i], fp::mul(s.w[i], r.q)); });
        case 0x22: return lanes(fd, dest, true, [&](int i) { return fp::add(s.w[i], r.i); });
        case 0x23: return lanes(fd, dest, true, [&](int i) { return fp::add(acc.w[i], fp::mul(s.w[i], r.i)); });
        case 0x24: return lanes(fd, dest, true, [&](int i) { return fp::sub(s.w[i], r.q); });
        case 0x25: return lanes(fd, dest, true, [&](int i) { return fp::sub(acc.w[i], fp::mul(s.w[i], r.q)); });
        case 0x26: return lanes(fd, dest, true, [&](int i) { return fp::sub(s.w[i], r.i); });
        case 0x27: return lanes(fd, dest, true, [&](int i) { return fp::sub(acc.w[i], fp::mul(s.w[i], r.i)); });
        case 0x28: return lanes(fd, dest, true, [&](int i) { return fp::add(s.w[i], t.w[i]); });
        case 0x29: return lanes(fd, dest, true, [&](int i) { return fp::add(acc.w[i], fp::mul(s.w[i], t.w[i])); });
        case 0x2A: return lanes(fd, dest, true, [&](int i) { return fp::mul(s.w[i], t.w[i]); });
        case 0x2B: return lanes(fd, dest, false, [&](int i) { return fp::max(s.w[i], t.w[i]); });
        case 0x2C: return lanes(fd, dest, true, [&](int i) { return fp::sub(s.w[i], t.w[i]); });
        case 0x2D: return lanes(fd, dest, true, [&](int i) { return fp::sub(acc.w[i], fp::mul(s.w[i], t.w[i])); });
        case 0x2E: {
            UpperOut o;
            o.target = static_cast<int>(fd);
            o.dest = 0xEu;
            o.flags = true;
            o.value.w[0] = fp::sub(acc.w[0], fp::mul(s.w[1], t.w[2]));
            o.value.w[1] = fp::sub(acc.w[1], fp::mul(s.w[2], t.w[0]));
            o.value.w[2] = fp::sub(acc.w[2], fp::mul(s.w[0], t.w[1]));
            return o;
        }
        case 0x2F: return lanes(fd, dest, false, [&](int i) { return fp::min(s.w[i], t.w[i]); });
        default: return UpperOut{};
        }
    }
    const unsigned index = ((w >> 6) & 31u) * 4u + (funct & 3u);
    switch (index) {
    case 0x00: case 0x01: case 0x02: case 0x03: return lanes(kAcc, dest, true, [&](int i) { return fp::add(s.w[i], b); });
    case 0x04: case 0x05: case 0x06: case 0x07: return lanes(kAcc, dest, true, [&](int i) { return fp::sub(s.w[i], b); });
    case 0x08: case 0x09: case 0x0A: case 0x0B: return lanes(kAcc, dest, true, [&](int i) { return fp::add(acc.w[i], fp::mul(s.w[i], b)); });
    case 0x0C: case 0x0D: case 0x0E: case 0x0F: return lanes(kAcc, dest, true, [&](int i) { return fp::sub(acc.w[i], fp::mul(s.w[i], b)); });
    case 0x10: case 0x11: case 0x12: case 0x13: {
        static const int kFrac[4] = {0, 4, 12, 15};
        return lanes(ft, dest, false, [&](int i) { return fp::from_fixed(s.sw[i], kFrac[index & 3u]); });
    }
    case 0x14: case 0x15: case 0x16: case 0x17: {
        static const int kFrac[4] = {0, 4, 12, 15};
        return lanes(ft, dest, false, [&](int i) { return fp::to_fixed(s.w[i], kFrac[index & 3u]); });
    }
    case 0x18: case 0x19: case 0x1A: case 0x1B: return lanes(kAcc, dest, true, [&](int i) { return fp::mul(s.w[i], b); });
    case 0x1C: return lanes(kAcc, dest, true, [&](int i) { return fp::mul(s.w[i], r.q); });
    case 0x1D: return lanes(ft, dest, false, [&](int i) { return s.w[i] & fp::kAbs; });
    case 0x1E: return lanes(kAcc, dest, true, [&](int i) { return fp::mul(s.w[i], r.i); });
    case 0x1F: {
        UpperOut o;
        o.has_clip = true;
        o.clip = vuops::clip_value(r, s, t.w[3]);
        return o;
    }
    case 0x20: return lanes(kAcc, dest, true, [&](int i) { return fp::add(s.w[i], r.q); });
    case 0x21: return lanes(kAcc, dest, true, [&](int i) { return fp::add(acc.w[i], fp::mul(s.w[i], r.q)); });
    case 0x22: return lanes(kAcc, dest, true, [&](int i) { return fp::add(s.w[i], r.i); });
    case 0x23: return lanes(kAcc, dest, true, [&](int i) { return fp::add(acc.w[i], fp::mul(s.w[i], r.i)); });
    case 0x24: return lanes(kAcc, dest, true, [&](int i) { return fp::sub(s.w[i], r.q); });
    case 0x25: return lanes(kAcc, dest, true, [&](int i) { return fp::sub(acc.w[i], fp::mul(s.w[i], r.q)); });
    case 0x26: return lanes(kAcc, dest, true, [&](int i) { return fp::sub(s.w[i], r.i); });
    case 0x27: return lanes(kAcc, dest, true, [&](int i) { return fp::sub(acc.w[i], fp::mul(s.w[i], r.i)); });
    case 0x28: return lanes(kAcc, dest, true, [&](int i) { return fp::add(s.w[i], t.w[i]); });
    case 0x29: return lanes(kAcc, dest, true, [&](int i) { return fp::add(acc.w[i], fp::mul(s.w[i], t.w[i])); });
    case 0x2A: return lanes(kAcc, dest, true, [&](int i) { return fp::mul(s.w[i], t.w[i]); });
    case 0x2C: return lanes(kAcc, dest, true, [&](int i) { return fp::sub(s.w[i], t.w[i]); });
    case 0x2D: return lanes(kAcc, dest, true, [&](int i) { return fp::sub(acc.w[i], fp::mul(s.w[i], t.w[i])); });
    case 0x2E: {
        UpperOut o;
        o.target = kAcc;
        o.dest = 0xEu;
        o.flags = true;
        o.value.w[0] = fp::mul(s.w[1], t.w[2]);
        o.value.w[1] = fp::mul(s.w[2], t.w[0]);
        o.value.w[2] = fp::mul(s.w[0], t.w[1]);
        return o;
    }
    default: return UpperOut{};
    }
}

struct Decoded {
    std::uint32_t lo = 0, hi = 0;
    bool valid = false;
    VfUse use;
};

Decoded g_decoded[512];
// Only flag/clip/quotient readers make pipeline issue cycles observable.
bool g_clock_used = true;
bool g_scan = true;
constexpr std::uint32_t kScanPages = 0xffu;
std::uint32_t g_scan_dirty = kScanPages;
std::uint32_t g_clock_pages{};

Decoded decode_upper(std::uint32_t lo, std::uint32_t hi) {
    return {lo, hi, true, vf_use(lo, hi)};
}

bool scan_page(const std::uint8_t *code) {
    for (std::uint32_t pc = 0; pc < 512u; pc += 8) {
        std::uint32_t lo, hi;
        std::memcpy(&lo, code + pc, 4);
        std::memcpy(&hi, code + pc + 4, 4);
        if (reads_q(hi)) return true;
        if (hi & 0x80000000u) continue;
        switch (lo >> 25) {
        case 0x10: case 0x11: case 0x12: case 0x13: case 0x14: case 0x15:
        case 0x16: case 0x17: case 0x18: case 0x1A: case 0x1B: case 0x1C:
            return true;
        case 0x40:
            if (waits_q(lo, hi) || q_unit_latency(lo, hi)) return true;
            break;
        default: break;
        }
    }
    return false;
}

void scan_hazards(const std::uint8_t *code) {
    // Keep unexamined pages dirty when an unchanged page already proves a
    // reader exists. Removing that last witness resumes the pending scan.
    while (g_scan_dirty && !g_clock_pages) {
        const auto page = std::countr_zero(g_scan_dirty);
        const auto bit = std::uint32_t{1} << page;
        if (scan_page(code + (page << 9))) g_clock_pages |= bit;
        g_scan_dirty &= ~bit;
    }
    g_clock_used = g_clock_pages != 0;
    g_scan = false;
}

void commit(Vu0Regs &r, const UpperOut &o) {
    if (o.target < 0) return;
    if (o.target > 0) {
        Reg128 &dst = o.target == kAcc ? r.acc : r.vf[o.target];
        for (int i = 0; i < 4; ++i)
            if (o.dest & (8u >> i)) dst.w[i] = o.value.w[i];
    }
    if (o.flags) set_flags(r, o.value, o.dest);
}

std::uint8_t *qword(Unit &u, std::uint32_t index) {
    return u.data + (index & (u.data_qwords - 1)) * 16;
}

void store_vi(Vu0Regs &r, unsigned index, std::uint32_t value) {
    if (index) r.vi[index] = static_cast<std::uint16_t>(value);
}

// A VU branch that reads an integer register the instruction right before it
// wrote sees the value from before that write: the integer pipeline commits
// after the branch unit reads, and compiled game code counts on it (a loop
// that decrements its counter just before testing it runs one pass more). A
// flag reading instruction (FMAND, FCAND...) writing the register does not
// delay it. PCSX2 calls this the branch VI delay.
struct BranchView {
    struct Step {
        std::uint16_t before{};
        std::uint8_t reg{};
    };
    std::array<Step,4> hist{};

    // The newest contiguous writes to the same non-exempt register
    // hide that one register from a conditional branch. Other VI
    // operands read the live state (the branch reads before it writes).
    Step resolve() const {
        const auto reg=hist[0].reg;
        if(!reg) return {};
        auto value=hist[0].before;
        for(unsigned i=1;i<hist.size() && hist[i].reg==reg;++i)
            value=hist[i].before;
        return {value,reg};
    }
    static Step capture(const Vu0Regs &r,std::uint32_t lo,std::uint32_t hi) {
        const auto reg=vi_written_reg(lo,hi);
        if(!reg || branch_delay_exempt(lo)) return {};
        return {r.vi[reg],static_cast<std::uint8_t>(reg)};
    }
    void commit(Step step) {
        for(unsigned i=static_cast<unsigned>(hist.size())-1;i>0;--i)
            hist[i]=hist[i-1];
        hist[0]=step;
    }
};

void lower(Unit &u, std::uint32_t w, std::uint32_t pc, std::uint32_t &npc, bool &branch, const BranchView &view) {
    Vu0Regs &r = *u.regs;
    const unsigned dest = (w >> 21) & 15u, it = (w >> 16) & 15u, is = (w >> 11) & 15u, id = (w >> 6) & 15u;
    const std::uint32_t ft = (w >> 16) & 31u, fs = (w >> 11) & 31u;
    const std::int32_t imm11 = static_cast<std::int32_t>(w << 21) >> 21;
    const auto clip_flags = [&]() { return u.pipe ? u.pipe->clip() : r.clip; };
    const auto status_flags = [&]() { return u.pipe ? u.pipe->status() : r.status; };
    const auto mac_flags_now = [&]() { return u.pipe ? u.pipe->mac() : r.mac; };
    const auto branch_to = [&](std::uint32_t target) {
        npc = target & u.code_mask;
        branch = true;
    };
    if ((w >> 25) == 0x40u) {
        const unsigned funct = w & 63u;
        if (funct < 0x3C) {
            switch (funct) {
            case 0x30: store_vi(r, id, r.vi[is] + r.vi[it]); break;
            case 0x31: store_vi(r, id, r.vi[is] - r.vi[it]); break;
            case 0x32: store_vi(r, it, r.vi[is] + static_cast<std::uint32_t>(static_cast<std::int32_t>(((w >> 6) & 31u) << 27) >> 27)); break;
            case 0x34: store_vi(r, id, r.vi[is] & r.vi[it]); break;
            case 0x35: store_vi(r, id, r.vi[is] | r.vi[it]); break;
            default:
                if (g_reported++ < 32) std::fprintf(stderr, "[vu] lower op 0x%08X at 0x%04X\n", w, pc);
                break;
            }
            return;
        }
        const unsigned index = ((w >> 6) & 31u) * 4u + (funct & 3u);
        const unsigned fsf = (w >> 21) & 3u, ftf = (w >> 23) & 3u;
        switch (index) {
        case 0x30: if (ft) for (int i = 0; i < 4; ++i) if (dest & (8u >> i)) r.vf[ft].w[i] = r.vf[fs].w[i]; break;
        case 0x31: if (ft) { const Reg128 s = r.vf[fs]; for (int i = 0; i < 4; ++i) if (dest & (8u >> i)) r.vf[ft].w[i] = s.w[(i + 1) & 3]; } break;
        case 0x34: {
            const std::uint8_t *q = qword(u, r.vi[is]);
            if (ft) for (int i = 0; i < 4; ++i) if (dest & (8u >> i)) std::memcpy(&r.vf[ft].w[i], q + i * 4, 4);
            store_vi(r, is, r.vi[is] + 1u);
            break;
        }
        case 0x35: {
            std::uint8_t *q = qword(u, r.vi[it]);
            for (int i = 0; i < 4; ++i) if (dest & (8u >> i)) std::memcpy(q + i * 4, &r.vf[fs].w[i], 4);
            store_vi(r, it, r.vi[it] + 1u);
            break;
        }
        case 0x36: {
            store_vi(r, is, r.vi[is] - 1u);
            const std::uint8_t *q = qword(u, r.vi[is]);
            if (ft) for (int i = 0; i < 4; ++i) if (dest & (8u >> i)) std::memcpy(&r.vf[ft].w[i], q + i * 4, 4);
            break;
        }
        case 0x37: {
            store_vi(r, it, r.vi[it] - 1u);
            std::uint8_t *q = qword(u, r.vi[it]);
            for (int i = 0; i < 4; ++i) if (dest & (8u >> i)) std::memcpy(q + i * 4, &r.vf[fs].w[i], 4);
            break;
        }
        case 0x38: {
            const std::uint32_t before = u.pipe ? u.pipe->begin_q(r) : r.q;
            vu::div(r, r.vf[fs].w[fsf], r.vf[ft].w[ftf]);
            if (u.pipe) u.pipe->end_q(r, before, 7);
            break;
        }
        case 0x39: {
            const std::uint32_t before = u.pipe ? u.pipe->begin_q(r) : r.q;
            vu::sqrt(r, r.vf[ft].w[ftf]);
            if (u.pipe) u.pipe->end_q(r, before, 7);
            break;
        }
        case 0x3A: {
            const std::uint32_t before = u.pipe ? u.pipe->begin_q(r) : r.q;
            vu::rsqrt(r, r.vf[fs].w[fsf], r.vf[ft].w[ftf]);
            if (u.pipe) u.pipe->end_q(r, before, 13);
            break;
        }
        case 0x3B: if (u.pipe) u.pipe->flush_q(r); break;
        case 0x3C: store_vi(r, it, r.vf[fs].w[fsf]); break;
        case 0x3D: if (ft) { const std::uint32_t v = static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int16_t>(r.vi[is]))); for (int i = 0; i < 4; ++i) if (dest & (8u >> i)) r.vf[ft].w[i] = v; } break;
        case 0x3E: {
            const std::uint8_t *q = qword(u, r.vi[is]);
            for (int i = 0; i < 4; ++i)
                if (dest & (8u >> i)) {
                    std::uint16_t v;
                    std::memcpy(&v, q + i * 4, 2);
                    store_vi(r, it, v);
                    break;
                }
            break;
        }
        case 0x3F: {
            std::uint8_t *q = qword(u, r.vi[is]);
            const std::uint32_t v = r.vi[it];
            for (int i = 0; i < 4; ++i) if (dest & (8u >> i)) std::memcpy(q + i * 4, &v, 4);
            break;
        }
        case 0x40:
            r.r = vu::rand_next(r.r);
            if (ft) for (int i = 0; i < 4; ++i) if (dest & (8u >> i)) r.vf[ft].w[i] = r.r | fp::kOne;
            break;
        case 0x41: if (ft) for (int i = 0; i < 4; ++i) if (dest & (8u >> i)) r.vf[ft].w[i] = (r.r & 0x7FFFFFu) | fp::kOne; break;
        case 0x42: r.r = r.vf[fs].w[fsf] & 0x7FFFFFu; break;
        case 0x43: r.r = (r.r ^ r.vf[fs].w[fsf]) & 0x7FFFFFu; break;
        case 0x68: store_vi(r, it, 0u); break;
        case 0x69: store_vi(r, it, vif::itop(0)); break;
        case 0x64: case 0x6C:
        case 0x70: case 0x71: case 0x72: case 0x73: case 0x74: case 0x75: case 0x76:
        case 0x78: case 0x79: case 0x7A: case 0x7B: case 0x7C: case 0x7D: case 0x7E:
            throw std::runtime_error("Unsupported VU0 micro instruction");
        default:
            if (g_reported++ < 32) std::fprintf(stderr, "[vu] lower special 0x%X (0x%08X) at 0x%04X\n", index, w, pc);
            break;
        }
        return;
    }
    const std::uint32_t target = pc + 8u + static_cast<std::uint32_t>(imm11) * 8u;
    switch (w >> 25) {
    case 0x00: {
        const std::uint8_t *q = qword(u, r.vi[is] + static_cast<std::uint32_t>(imm11));
        if (ft) for (int i = 0; i < 4; ++i) if (dest & (8u >> i)) std::memcpy(&r.vf[ft].w[i], q + i * 4, 4);
        break;
    }
    case 0x01: {
        std::uint8_t *q = qword(u, r.vi[it] + static_cast<std::uint32_t>(imm11));
        for (int i = 0; i < 4; ++i) if (dest & (8u >> i)) std::memcpy(q + i * 4, &r.vf[fs].w[i], 4);
        break;
    }
    case 0x04: {
        const std::uint8_t *q = qword(u, r.vi[is] + static_cast<std::uint32_t>(imm11));
        for (int i = 0; i < 4; ++i)
            if (dest & (8u >> i)) {
                std::uint16_t v;
                std::memcpy(&v, q + i * 4, 2);
                store_vi(r, it, v);
                break;
            }
        break;
    }
    case 0x05: {
        std::uint8_t *q = qword(u, r.vi[is] + static_cast<std::uint32_t>(imm11));
        const std::uint32_t v = r.vi[it];
        for (int i = 0; i < 4; ++i) if (dest & (8u >> i)) std::memcpy(q + i * 4, &v, 4);
        break;
    }
    case 0x08: store_vi(r, it, r.vi[is] + (((w >> 10) & 0x7800u) | (w & 0x7FFu))); break;
    case 0x09: store_vi(r, it, r.vi[is] - (((w >> 10) & 0x7800u) | (w & 0x7FFu))); break;
    case 0x10: store_vi(r, 1, (clip_flags() & 0xFFFFFFu) == (w & 0xFFFFFFu) ? 1u : 0u); break;
    case 0x11:
        r.clip = w & 0xFFFFFFu;
        if (u.pipe) u.pipe->set_clip(r.clip, u.pipe->t - 4u);
        break;
    case 0x12: store_vi(r, 1, (clip_flags() & w & 0xFFFFFFu) ? 1u : 0u); break;
    case 0x13: store_vi(r, 1, ((clip_flags() | w) & 0xFFFFFFu) == 0xFFFFFFu ? 1u : 0u); break;
    case 0x14: store_vi(r, it, (status_flags() & 0xFFFu) == ((((w >> 10) & 0x800u) | (w & 0x7FFu))) ? 1u : 0u); break;
    case 0x15:
        if (u.pipe) {
            u.fsset = static_cast<std::int32_t>((((w >> 10) & 0x800u) | (w & 0x7FFu)) & 0xFC0u);
            break;
        }
        r.status = (status_flags() & 0x3Fu) | ((((w >> 10) & 0x800u) | (w & 0x7FFu)) & 0xFC0u);
        break;
    case 0x16: store_vi(r, it, status_flags() & (((w >> 10) & 0x800u) | (w & 0x7FFu))); break;
    case 0x17: store_vi(r, it, (status_flags() & 0xFFFu) | (((w >> 10) & 0x800u) | (w & 0x7FFu))); break;
    case 0x18: store_vi(r, it, (mac_flags_now() & 0xFFFFu) == r.vi[is] ? 1u : 0u); break;
    case 0x1A: store_vi(r, it, mac_flags_now() & r.vi[is]); break;
    case 0x1B: store_vi(r, it, (mac_flags_now() & 0xFFFFu) | r.vi[is]); break;
    case 0x1C: store_vi(r, it, clip_flags() & 0xFFFu); break;
    case 0x20: branch_to(target); break;
    case 0x21: store_vi(r, it, (pc + 16u) / 8u); branch_to(target); break;
    case 0x24: branch_to(static_cast<std::uint32_t>(r.vi[is]) * 8u); break;
    case 0x25: { const std::uint32_t t = static_cast<std::uint32_t>(r.vi[is]) * 8u; store_vi(r, it, (pc + 16u) / 8u); branch_to(t); break; }
    case 0x28: case 0x29: case 0x2C: case 0x2D: case 0x2E: case 0x2F: {
        const auto delayed = view.resolve();
        const auto bvi = [&](unsigned k) -> std::uint16_t {
            return delayed.reg && delayed.reg == k ? delayed.before : r.vi[k];
        };
        const auto value = bvi(is);
        switch (w >> 25) {
        case 0x28: if (value == bvi(it)) branch_to(target); break;
        case 0x29: if (value != bvi(it)) branch_to(target); break;
        case 0x2C: if (static_cast<std::int16_t>(value) < 0) branch_to(target); break;
        case 0x2D: if (static_cast<std::int16_t>(value) > 0) branch_to(target); break;
        case 0x2E: if (static_cast<std::int16_t>(value) <= 0) branch_to(target); break;
        case 0x2F: if (static_cast<std::int16_t>(value) >= 0) branch_to(target); break;
        }
        break;
    }
    default:
        if (g_reported++ < 32) std::fprintf(stderr, "[vu] lower 0x%08X at 0x%04X\n", w, pc);
        break;
    }
}

}

Vu0Regs &regs() { return g_cpu.vu0; }
std::uint32_t tpc() { return g_cpu.vu0.tpc; }

std::unordered_map<std::uint64_t, ProgramFn> g_vu0_programs;
void run_reference(std::uint32_t address);
// A program seen at an entry before: the instruction pairs it can reach (as runs of addresses) and their code. When the code is
// uploaded again and those pairs hold the same code, reachable() would find the same pairs and program_key() the same key.
struct Candidate {
    std::vector<std::uint32_t> runs;
    std::unique_ptr<std::uint8_t[]> code;
    std::uint64_t key = 0;
    std::uint32_t pages = 0;
};

bool candidate_matches(const Candidate &c, const std::uint8_t *unit_code) {
    const std::uint8_t *code = c.code.get();
    for (std::size_t i = 0; i < c.runs.size(); i += 2) {
        if (std::memcmp(unit_code + c.runs[i], code, c.runs[i + 1]) != 0) return false;
        code += c.runs[i + 1];
    }
    return true;
}

Candidate make_candidate(const std::vector<std::uint32_t> &pcs, const std::uint8_t *unit_code) {
    // The reachability walk supplies ascending, unique PCs.
    Candidate c;
    if (pcs.empty()) return c;
    c.code = std::make_unique_for_overwrite<std::uint8_t[]>(pcs.size() * 8u);
    auto *saved = c.code.get();
    for (std::size_t first = 0; first < pcs.size();) {
        auto end = first + 1;
        while (end < pcs.size() && pcs[end] == pcs[end - 1] + 8u) ++end;
        const auto pc = pcs[first];
        const auto bytes = static_cast<std::uint32_t>((end - first) * 8u);
        c.runs.push_back(pc);
        c.runs.push_back(bytes);
        c.pages |= code_page_mask(pc, bytes);
        // Store, and later compare, the exact reachable bytes (not a hash).
        std::memcpy(saved, unit_code + pc, bytes);
        saved += bytes;
        first = end;
    }
    return c;
}

// Only the selected candidate is known to have matched at the entry's
// previous generation. A reset or explicit registration/blacklist invalidation
// discards that proof and goes through ordinary full witness matching.
bool candidate_matches_dirty(const Candidate &c, const std::uint8_t *unit_code,
                             std::uint64_t previous) {
    constexpr std::uint32_t page_bytes = 512;
    std::uint32_t dirty = 0;
    for (auto pages = c.pages; pages; pages &= pages - 1) {
        const unsigned page = std::countr_zero(pages);
        if (g_code_pages[page] > previous) dirty |= 1u << page;
    }
    const auto *saved = c.code.get();
    for (std::size_t i = 0; i < c.runs.size(); i += 2) {
        const auto pc = c.runs[i], bytes = c.runs[i + 1];
        for (auto pages = dirty & code_page_mask(pc, bytes); pages; pages &= pages - 1) {
            const auto page = std::countr_zero(pages) * page_bytes;
            const auto start = std::max(pc, page);
            const auto end = std::min(pc + bytes, page + page_bytes);
            if (std::memcmp(unit_code + start, saved + (start - pc), end - start) != 0)
                return false;
        }
        saved += bytes;
    }
    return true;
}

template<class Entry>
const Candidate *find_candidate(Entry &e, const std::uint8_t *unit_code,
                                std::uint64_t previous) {
    auto skip = e.candidates.size();
    if (previous && g_full_code_change <= previous && e.selected < skip) {
        skip = e.selected;
        const auto &c = e.candidates[skip];
        if (candidate_matches_dirty(c, unit_code, previous)) return &c;
    }
    for (std::size_t i = 0; i < e.candidates.size(); ++i) {
        if (i == skip || !candidate_matches(e.candidates[i], unit_code)) continue;
        e.selected = static_cast<std::uint32_t>(i);
        return &e.candidates[i];
    }
    return nullptr;
}

template<std::uint32_t Limit, class Entry>
void remember_candidate(Entry &e, Candidate c) {
    if (e.candidates.size() < Limit) {
        e.selected = static_cast<std::uint32_t>(e.candidates.size());
        e.candidates.push_back(std::move(c));
    } else {
        e.selected = e.next++ % Limit;
        e.candidates[e.selected] = std::move(c);
    }
}

struct Vu0Entry {
    std::uint64_t generation = 0, key = 0;
    std::uint32_t pages = 0;
    ProgramFn function = nullptr;
    std::vector<Candidate> candidates;  // the programs seen at this entry (only their keys are used: the function is looked up again)
    std::uint32_t next = 0, selected = UINT32_MAX;
};
Vu0Entry g_vu0_entries[512];
std::unordered_set<std::uint64_t> g_vu0_rejected;
std::uint64_t g_vu0_compiled = 0, g_vu0_interpreted = 0, g_vu0_checked = 0, g_vu0_mismatches = 0;

ProgramFn lookup_vu0(std::uint32_t address) {
    address &= 4095u;
    Vu0Entry &e = g_vu0_entries[address >> 3];
    if (e.generation == g_generation) return e.function;
    const auto previous = e.generation;
    e.generation = g_generation;
    if (unchanged_code(previous, e.pages)) return e.function;
    // A game that uploads its VU0 code again and again (Silent Hill 2, several times a frame) finds the key of a program it ran before
    // by comparing the code of that program's pairs instead of walking the code and hashing it again (with two allocations).
    const Candidate *known = find_candidate(e, g_vu0_code, previous);
    if (known) {
        e.key = known->key;
        e.pages = known->pages;
    } else {
        std::vector<std::uint32_t> pcs = reachable(g_vu0_code, 4095u, address);
        e.key = program_key(g_vu0_code, pcs, address);
        Candidate c = make_candidate(pcs, g_vu0_code);
        c.key = e.key;
        e.pages = c.pages;
        remember_candidate<4>(e, std::move(c));
    }
    const auto it = g_vu0_programs.find(e.key);
    e.function = it == g_vu0_programs.end() || g_vu0_rejected.count(e.key) ? nullptr : it->second;
    static const std::string record = ps2::os::env("PS2_VU0_RECORD");
    // Each program is looked for on disk once per run: a window run records by default, and a game that uploads its VU0 code often
    // (Silent Hill 2) asked the file system on every upload, about 14 % of the emulation thread on Windows. A known
    // program (same key, same entry) was handled when it was first seen.
    static std::unordered_set<std::string> recorded;
    if (!known && !e.function && !record.empty()) {
        char name[64];
        std::snprintf(name, sizeof name, "%016llX_%04X.bin", static_cast<unsigned long long>(e.key), address);
        if (recorded.insert(name).second) {
            const auto path = ps2::os::path(record) / name;
            if (!std::filesystem::exists(path)) {
                std::filesystem::create_directories(ps2::os::path(record));
                std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char *>(g_vu0_code), 4096);
            }
        }
    }
    return e.function;
}

std::uint64_t vu0_key(std::uint32_t entry) {
    lookup_vu0(entry);
    return g_vu0_entries[(entry & 4095u) >> 3].key;
}

std::uint64_t g_vu0_restarts = 0;

void vu0_restart(std::uint32_t entry) {
    if (++g_vu0_restarts == 1 || g_vu0_restarts % 100000 == 0)
        std::fprintf(stderr, "[vu0] a compiled program at %04X called code it does not know; ran it in the interpreter (%llu times)\n", entry & 4095u,
                     static_cast<unsigned long long>(g_vu0_restarts));
    run_reference(entry);
}

// The interpreter's VU0 calls (JALR): where they go is recorded as a program of its own (PS2_VU0_RECORD), so the next build compiles the
// subroutine into the program that calls it (vurecomp_gen.cpp, vu0_calls).
void note_vu0_call(std::uint32_t target) {
    static const bool recording = !ps2::os::env("PS2_VU0_RECORD").empty();
    if (recording) lookup_vu0(target);
}

bool same_vu0_regs(const Vu0Regs &a, const Vu0Regs &b) {
    // Compare architectural state, excluding compiler/ABI-dependent padding.
    return std::memcmp(a.vf, b.vf, sizeof a.vf) == 0 && std::memcmp(&a.acc, &b.acc, sizeof a.acc) == 0 &&
           std::memcmp(a.vi, b.vi, sizeof a.vi) == 0 && a.q == b.q && a.p == b.p && a.i == b.i && a.r == b.r &&
           a.mac == b.mac && a.status == b.status && a.clip == b.clip && a.cmsar0 == b.cmsar0 && a.tpc == b.tpc;
}

bool stopped() { return ps2::halted(); }

bool run_compiled_vu0(std::uint32_t address) {
    const ProgramFn fn = lookup_vu0(address);
    static const bool interpret_only = std::getenv("PS2_VU0_INTERPRET") != nullptr;
    if (!fn || interpret_only) return false;
    static const bool verify = std::getenv("PS2_VU0_VERIFY") != nullptr;
    if (!verify) { fn(g_cpu.vu0, g_vu0_mem); return true; }
    // Both executions start from identical state. Retain the exact result on a
    // mismatch and blacklist the program, so verification never installs bad state.
    const Vu0Regs before = g_cpu.vu0;
    std::uint8_t memory[4096], after_memory[4096];
    std::memcpy(memory, g_vu0_mem, sizeof memory);
    fn(g_cpu.vu0, g_vu0_mem);
    const Vu0Regs after = g_cpu.vu0;
    std::memcpy(after_memory, g_vu0_mem, sizeof after_memory);
    g_cpu.vu0 = before;
    std::memcpy(g_vu0_mem, memory, sizeof memory);
    run_reference(address);
    auto &checked = g_vu0_checked;
    auto &mismatches = g_vu0_mismatches;
    ++checked;
    const bool registers_match = same_vu0_regs(after, g_cpu.vu0);
    if (!registers_match || std::memcmp(after_memory, g_vu0_mem, sizeof after_memory)) {
        ++mismatches;
        Vu0Entry &e = g_vu0_entries[(address & 4095u) >> 3];
        std::fprintf(stderr, "[vu0-check] key %016llX entry %04X mismatch: regs %d mem %d; using reference\n",
                     static_cast<unsigned long long>(e.key), address,
                     !registers_match,
                     std::memcmp(after_memory, g_vu0_mem, sizeof after_memory) != 0);
        g_vu0_rejected.insert(e.key);
        for (Vu0Entry &entry : g_vu0_entries) entry.generation = 0;
    }
    if (checked == 1 || checked % 10000 == 0)
        std::fprintf(stderr, "[vu0-check-summary] %llu calls, %llu mismatches\n", static_cast<unsigned long long>(checked), static_cast<unsigned long long>(mismatches));
    return true;
}


void code_changed() { code_changed(UINT32_MAX); }

void code_changed(std::uint32_t pages) {
    if (!pages) return;
    const auto dirty = pages & kScanPages;
    g_scan_dirty |= dirty;
    g_clock_pages &= ~dirty;
    g_scan = !g_clock_pages;
    const auto generation = ++g_generation;
    if (pages == UINT32_MAX) {
        g_full_code_change = generation;
        return;
    }
    for (auto changed = dirty; changed; changed &= changed - 1)
        g_code_pages[std::countr_zero(changed)] = generation;
}

void register_programs(const Program *programs, std::uint32_t count) {
    for (std::uint32_t i = 0; i < count; ++i)
        if (programs[i].function) g_vu0_programs[programs[i].key] = programs[i].function;
    for (Vu0Entry &entry : g_vu0_entries) entry.generation = 0;
    if (count) std::fprintf(stderr, "[vu0] Statically registered %u compiled vector programs\n", count);
}

std::uint32_t itop() { return vif::itop(0); }
void interpret(std::uint32_t pc) { run_reference(pc); }

void run(std::uint32_t address) {
    static const bool report = [] {
        if (std::getenv("PS2_VU0_STATS") || std::getenv("PS2_VU0_VERIFY")) std::atexit([] {
            std::fprintf(stderr, "[vu0] compiled %llu interpreted %llu checked %llu mismatches %llu restarts %llu\n",
                static_cast<unsigned long long>(g_vu0_compiled), static_cast<unsigned long long>(g_vu0_interpreted),
                static_cast<unsigned long long>(g_vu0_checked), static_cast<unsigned long long>(g_vu0_mismatches),
                static_cast<unsigned long long>(g_vu0_restarts));
        });
        return true;
    }();
    (void)report;
    const bool compiled = run_compiled_vu0(address);
    if (compiled) ++g_vu0_compiled; else ++g_vu0_interpreted;
    static const bool stats = std::getenv("PS2_VU0_STATS") != nullptr;
    if (stats && (g_vu0_compiled + g_vu0_interpreted) % 1000000 == 0)
        std::fprintf(stderr, "[vu0] compiled %llu interpreted %llu restarts %llu\n",
                     static_cast<unsigned long long>(g_vu0_compiled), static_cast<unsigned long long>(g_vu0_interpreted),
                     static_cast<unsigned long long>(g_vu0_restarts));
    if (compiled) return;
    run_reference(address);
}

void run_reference(std::uint32_t address) {
    Unit u = unit_of();
    Vu0Regs &r = *u.regs;
    if (g_scan) scan_hazards(u.code);
    static const bool log_calls = std::getenv("PS2_VU0_LOG") != nullptr;
    auto log_state = [&](const char *tag) {  // PS2_VU0_LOG=1: what each VU0 call sees and leaves (hashes of the code, the data and the registers), to compare two runs
        auto fnv = [](const void *p, std::size_t len) { std::uint32_t h = 2166136261u; for (std::size_t i = 0; i < len; ++i) h = (h ^ static_cast<const std::uint8_t *>(p)[i]) * 16777619u; return h; };
        std::fprintf(stderr, "[%s] frame %llu addr %04X code %08X data %08X vf %08X vi", tag, static_cast<unsigned long long>(frame_count()), address, fnv(u.code, 4096), fnv(g_vu0_mem, 4096), fnv(u.regs->vf, 32 * 16));
        for (int i = 0; i < 16; ++i) std::fprintf(stderr, " %04X", u.regs->vi[i]);
        std::fprintf(stderr, " q %08X i %08X r %08X mac %04X st %03X clip %06X acc %08X\n", u.regs->q, u.regs->i, u.regs->r, u.regs->mac, u.regs->status, u.regs->clip, fnv(&u.regs->acc, 16));
    };
    if (log_calls) log_state("vu0call");
    const bool clock = g_clock_used;
    vuops::FlagPipe pipe;
    pipe.start(r);
    u.pipe = &pipe;
    std::uint32_t vf_ready[32][4] = {}, vi_ready[16] = {};
    Decoded *cache = g_decoded;
    std::uint32_t pc = address & u.code_mask, npc = (pc + 8u) & u.code_mask;
    bool ending = false;
    BranchView view;
    for (std::uint32_t steps = 0; steps < 1'000'000; ++steps) {
        if (!(steps & 0xFFu) && halted()) return;  // the window was closed: a program that does not end must not hold the close up for seconds
        std::uint32_t lo, hi;
        std::memcpy(&lo, u.code + pc, 4);
        std::memcpy(&hi, u.code + pc + 4, 4);
        const std::uint32_t current = pc;
        pc = npc;
        npc = (npc + 8u) & u.code_mask;
        if (clock) {
            Decoded &d = cache[current >> 3];
            if (!d.valid || d.lo != lo || d.hi != hi) d = decode_upper(lo, hi);
            pipe.t = issue_cycle(d.use, pipe.t + 1u, vf_ready, vi_ready, pipe.q_ready);
            retire(d.use, pipe.t, vf_ready, vi_ready);
        } else {
            ++pipe.t;
        }
        read_q(u, pipe, r, current, hi);
        UpperOut out = upper(r, hi);
        bool branch = false;
        const auto was=BranchView::capture(r,lo,hi);
        if (hi & 0x80000000u) {
            r.i = lo;
        } else {
            std::uint32_t target = npc;
            lower(u, lo, current, target, branch, view);
            if (branch) npc = target;
            if (branch && (lo >> 25) == 0x25u) note_vu0_call(target);
        }
        view.commit(was);
        commit(r, out);
        if (out.target >= 0 && out.flags) pipe.set_mac(r.mac, r.status);
        if (u.fsset >= 0) {
            r.status = (r.status & 0x3Fu) | static_cast<std::uint32_t>(u.fsset);
            pipe.force_mac(r.mac, r.status);
            u.fsset = -1;
        }
        if (out.has_clip) {
            r.clip = out.clip;
            pipe.set_clip(out.clip, pipe.t);
        }
        r.vf[0].d[0] = 0;
        r.vf[0].w[2] = 0;
        r.vf[0].w[3] = fp::kOne;
        r.vi[0] = 0;
        if (ending) {
            if (log_calls) log_state("vu0ret");
            pipe.flush_q(r);
            r.tpc = pc;
            return;
        }
        if (hi & 0x40000000u) ending = true;
    }
    std::fprintf(stderr, "[vu0] program at 0x%04X did not end\n", address);
    if (std::getenv("PS2_VU_TRACE_STUCK")) {  // where a program that never ends is stuck
        std::fprintf(stderr, "[vu0] stuck at pc 0x%04X, vi:", pc);
        for (int i = 0; i < 16; ++i) std::fprintf(stderr, " %04X", r.vi[i]);
        std::fprintf(stderr, "\n[vu0] code around pc:");
        for (std::uint32_t k = 0; k < 8; ++k) {
            const std::uint32_t a = (pc + k * 8u - 24u) & u.code_mask;
            std::uint32_t lo, hi;
            std::memcpy(&lo, u.code + a, 4);
            std::memcpy(&hi, u.code + a + 4, 4);
            std::fprintf(stderr, " [%04X] %08X %08X", a, hi, lo);
        }
        std::fprintf(stderr, "\n");
    }
}

}

namespace ps2 {

void vcallms(Cpu &, std::uint32_t address) { vu::run(address); }

}

__attribute__((weak)) void register_generated_vu0() {}

namespace ps2::vu {

void state(ps2::state::Stream &s) {
    s.tag("vu0");
    s.bytes(g_vu0_code, sizeof g_vu0_code);
    s.bytes(g_vu0_mem, sizeof g_vu0_mem);
    if (s.loading()) code_changed();
}

}
