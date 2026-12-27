#pragma once

#include "cpu.hpp"
#include "fpu.hpp"
#include "vu.hpp"
#include "vu_decode.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstring>

#define PS2_VU_INLINE inline __attribute__((always_inline))

namespace ps2::vu {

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
inline bool is_jump_register(std::uint32_t lo) { return lower_major(lo) == 0x24 || lower_major(lo) == 0x25; }
inline bool is_unconditional(std::uint32_t lo) { return lower_major(lo) == 0x20 || lower_major(lo) == 0x21; }
inline std::uint32_t branch_target(std::uint32_t lo, std::uint32_t pc, std::uint32_t mask) {
    const std::int32_t imm11 = static_cast<std::int32_t>(lo << 21) >> 21;
    return (pc + 8u + static_cast<std::uint32_t>(imm11) * 8u) & mask;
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

inline bool reads_q(std::uint32_t hi) {
    const unsigned funct = hi & 63u, op = funct < 0x3C ? funct : ((hi >> 6) & 31u) * 4u + (funct & 3u);
    return op == 0x1C || op == 0x20 || op == 0x21 || op == 0x24 || op == 0x25;
}

enum QRead : std::uint8_t { kQDynamic, kQNew, kQOld };

// One-based links encode every VU0 source PC, including zero.
// Prepending in source order gives the reverse branch order
// formerly obtained by pushing the ascending list onto a LIFO stack.
template<unsigned capacity> class QBranchIndex {
    static_assert(capacity && capacity<=65535 && std::has_single_bit(capacity));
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
        assert(mask == capacity*8u-1);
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

}  // namespace ps2::vu

namespace ps2::vuops {

PS2_VU_INLINE void flags(Vu0Regs &r, const Reg128 &v, unsigned dest) {
    vu::macro_flags(r, v, dest);
}

// The MAC, status and clip flags an instruction sets can be read four cycles later, and `t` counts cycles, not instructions:
// it is the cycle the current pair issued at, after the stalls of ps2::vu::issue_cycle.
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
