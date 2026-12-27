#include "vif.hpp"

#include "dmac.hpp"
#include "graphics_sync.hpp"
#include "hw.hpp"
#include "vu_micro.hpp"

#include "ps2/state.hpp"
#include "ps2/vif_transfer.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace ps2::vif {

namespace {

struct Unit : UnpackState {
    std::uint32_t stat = 0, err = 0, mark = 0, code = 0;
    std::uint32_t itops = 0, base = 0, ofst = 0, tops = 0, itop = 0, top = 0;
    bool dbf = false, stalled = false;
    std::vector<std::uint32_t> pending;
};

constexpr std::uint32_t kStatMrk = 0x40u, kStatVis = 0x400u, kStatInt = 0x800u;
// What the DMA can push into a stalled unit: 4 quadwords on VIF0, 8 on VIF1.
constexpr std::uint32_t kFifoWords[2] = {16u, 32u};

Unit g_units[2];
bool g_reported_unknown[2]{};

Unit &state(int unit) { return g_units[unit]; }

// VIF1 retains EE control and interrupt semantics only. Geometry and
// immutable images are owned directly by their native source adapters.
[[noreturn]] void retired_geometry_command(std::uint32_t command) {
    char message[128];
    std::snprintf(message,sizeof message,
        "Native scene received retired VU1 command 0x%08X",command);
    throw std::runtime_error(message);
}

void execute(int unit, std::uint32_t cmd, const std::uint32_t *data, Unit &u) {
    const std::uint32_t op = (cmd >> 24) & 0x7Fu, imm = cmd & 0xFFFFu;
    u.code = cmd;
    switch (op) {
    case 0x00: break;
    case 0x01:
        u.cycle = TransferCycle::decode(imm);
        break;
    case 0x02: u.ofst = imm & 0x3FFu; u.dbf = false; u.tops = u.base; break;
    case 0x03: u.base = imm & 0x3FFu; break;
    case 0x04: u.itops = imm & 0x3FFu; break;
    case 0x05: u.mode = imm & 3u; break;
    case 0x06: graphics_sync::set_path3_masked((imm >> 15) & 1u); break;
    case 0x07: u.mark = imm; u.stat |= kStatMrk; break;
    case 0x10: case 0x11: case 0x13: break;
    case 0x14: case 0x15:
        u.itop=u.itops; vu::run(imm*8u); break;
    case 0x17:
        u.itop=u.itops; vu::run(vu::tpc()); break;
    case 0x20: u.mask = data[0]; break;
    case 0x30: std::memcpy(u.row, data, 16); break;
    case 0x31: std::memcpy(u.col, data, 16); break;
    case 0x4A: {
        std::uint8_t *code = g_vu0_code;
        constexpr std::uint32_t size = 4096;
        const auto pages = vu::upload_program(code, size, cmd, data);
        if (pages) vu::code_changed(pages);
        break;
    }
    default:
        if ((op & 0x60u) == 0x60u) unpack(cmd, data, u, g_vu0_mem, sizeof g_vu0_mem / 16);
        else if (!g_reported_unknown[unit]) {
            g_reported_unknown[unit] = true;
            std::fprintf(stderr, "[vif%d] unknown command 0x%08X ignored (shown once)\n", unit, cmd);
        }
        break;
    }
    if ((cmd & 0x80000000u) && !(u.err & 1u)) {
        // The interrupt bit raises INT and stalls the unit before the next command, except on MARK, which only raises INT.
        u.stat |= kStatInt;
        if (op != 0x07) {
            u.stat |= kStatVis;
            u.stalled = true;
        }
        hw::intc_raise(4u + static_cast<unsigned>(unit));
    }
}

std::size_t run(int unit, const std::uint32_t *words, std::size_t count) {
    Unit &u = g_units[unit];
    std::size_t pos = 0;
    while (pos < count && !u.stalled) {
        const std::uint32_t cmd = words[pos];
        const auto op=(cmd>>24)&0x7fu;
        if (op==0x50 || op==0x51)
            graphics_sync::retired_transfer(graphics_sync::Port::vif_direct,(cmd&0xffffu) ? cmd&0xffffu : 65536u);
        if (unit == 1 && (op == 0x14 || op == 0x15 || op == 0x17 ||
                op == 0x4a || (op & 0x60u) == 0x60u))
            retired_geometry_command(cmd);
        const std::size_t start = pos + 1;
        const std::uint32_t need = data_words(cmd, u);
        if (start + need > count) {
            // CODE and the VIF0 NUM field are visible while waiting for data.
            u.code = cmd;
            if ((op & 0x60u) == 0x60u) u.num = (cmd >> 16) & 255u;
            break;
        }
        execute(unit, cmd, words + start, u);
        pos = start + need;
    }
    return pos;
}

void process(int unit) {
    Unit &u = state(unit);
    const std::size_t pos = run(unit, u.pending.data(), u.pending.size());
    u.pending.erase(u.pending.begin(), u.pending.begin() + static_cast<std::ptrdiff_t>(pos));
}

}

void reset() {
    for (Unit &u : g_units) u = Unit{};
    std::fill(std::begin(g_reported_unknown), std::end(g_reported_unknown), false);
}

std::uint32_t itop(int unit) { return g_units[unit].itop; }

// `count` words, not quadwords: the 64 bits of a DMA tag that a chain with the tag transfer enabled sends ahead of its data are two
// words, and a command waiting for data (an UNPACK that spans several tags) takes exactly those two.
void transfer_words(int unit, const std::uint32_t *words, std::uint32_t count) {
    Unit &u = state(unit);
    if (!u.pending.empty() && !u.stalled) {
        // An unstalled run keeps only its final, incomplete command.
        // Finish that command in owned storage, not the rest of this DMA feed.
        const std::size_t old = u.pending.size();
        const std::size_t command_words = 1 + data_words(u.pending.front(), u);
        if (old >= command_words) {
            // A restored FIFO need not have been left by this parser.
            if (count) u.pending.insert(u.pending.end(), words, words + count);
            process(unit);
            return;
        }
        const std::size_t missing = command_words - old;
        const std::size_t take = std::min<std::size_t>(count, missing);
        if (take) u.pending.insert(u.pending.end(), words, words + take);
        if (take < missing) return;
        run(unit, u.pending.data(), u.pending.size());
        u.pending.clear();
        words += take;
        count -= static_cast<std::uint32_t>(take);
    }
    if (!count) return;
    if (!u.stalled) {
        const std::size_t pos = run(unit, words, count);
        if (pos < count) u.pending.assign(words + pos, words + count);
    } else {
        u.pending.insert(u.pending.end(), words, words + count);
    }
}

void transfer(int unit, const std::uint8_t *data, std::uint32_t qwc) {
    transfer_words(unit, reinterpret_cast<const std::uint32_t *>(data), qwc * 4);
}

// The DMA keeps sending into a stalled unit until the unit's FIFO is full.
bool stalled(int unit) {
    const Unit &u = state(unit);
    return u.stalled && u.pending.size() > kFifoWords[unit];
}

std::uint32_t read(int unit, std::uint32_t reg) {
    const Unit &u = state(unit);
    switch (reg) {
    case 0x00: {
        // VPS: 2 while a command waits behind a stall, 1 while a command waits for its data.
        const std::uint32_t vps = u.pending.empty() ? 0u : u.stalled ? 2u : 1u;
        std::uint32_t stat = u.stat | vps | (u.dbf ? 0x80u : 0u);
        return stat;
    }
    case 0x20: return u.err;
    case 0x30: return u.mark;
    case 0x40: return u.cycle.encoded();
    case 0x50: return u.mode;
    case 0x60: return u.num;
    case 0x70: return u.mask;
    case 0x80: return u.code;
    case 0x90: return u.itops;
    case 0xA0: return u.base;
    case 0xB0: return u.ofst;
    case 0xC0: return u.tops;
    case 0xD0: return u.itop;
    case 0xE0: return u.top;
    default:
        if (reg >= 0x100 && reg < 0x140) return u.row[(reg - 0x100) >> 4];
        if (reg >= 0x140 && reg < 0x180) return u.col[(reg - 0x140) >> 4];
        return 0;
    }
}

void write(int unit, std::uint32_t reg, std::uint32_t value) {
    Unit &u = state(unit);
    switch (reg) {
    case 0x00:
        if (unit == 1) u.stat = (u.stat & ~0x800000u) | (value & 0x800000u);
        break;
    case 0x10:
        if (value & 1u) {
            // FBRST cancels the pending command but keeps the upload configuration.
            Unit fresh{};
            std::memcpy(fresh.row, u.row, sizeof fresh.row);
            std::memcpy(fresh.col, u.col, sizeof fresh.col);
            fresh.cycle = u.cycle;
            fresh.mode = u.mode;
            fresh.mask = u.mask;
            fresh.itops = u.itops;
            fresh.base = u.base;
            fresh.ofst = u.ofst;
            fresh.tops = u.base;  // the double-buffer flag is clear again, so the next buffer is at BASE
            u = fresh;
        }
        if (value & 8u) {
            u.stat &= ~0x3F00u;
            if (u.stalled) {
                u.stalled = false;
                process(unit);
                if (!stalled(unit)) dmac::resume(unit);
            }
        }
        break;
    case 0x20: u.err = value; break;
    case 0x30: u.mark = value; u.stat &= ~kStatMrk; break;
    default:
        if (reg >= 0x100 && reg < 0x140) u.row[(reg - 0x100) >> 4] = value;
        else if (reg >= 0x140 && reg < 0x180) u.col[(reg - 0x140) >> 4] = value;
        break;
    }
}

}

namespace ps2::vif {

void state(ps2::state::Stream &s) {
    s.tag("vif");
    for (Unit *u : {&g_units[0], &g_units[1]}) {
        s.pod(u->stat);
        s.pod(u->err);
        s.pod(u->mark);
        auto cycle = u->cycle.encoded();
        s.pod(cycle);
        if (s.loading()) u->cycle = TransferCycle::decode(cycle);
        s.pod(u->mode);
        s.pod(u->num);
        s.pod(u->mask);
        s.pod(u->code);
        s.pod(u->itops);
        s.pod(u->base);
        s.pod(u->ofst);
        s.pod(u->tops);
        s.pod(u->itop);
        s.pod(u->top);
        s.pod(u->row);
        s.pod(u->col);
        s.pod(u->dbf);
        s.pod(u->stalled);
        s.vec(u->pending);
    }

}

}
