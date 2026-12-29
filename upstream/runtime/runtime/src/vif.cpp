#include "vif.hpp"

#include "dmac.hpp"
#include "graphics_sync.hpp"
#include "ee/hw.hpp"
#include "vu_micro.hpp"

#include "ps2/state.hpp"
#include "ps2/vif_unit.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace ps2::vif {

namespace {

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
    if (!control(u, op, imm, data)) switch (op) {
    case 0x06: graphics_sync::set_path3_masked((imm >> 15) & 1u); break;
    case 0x14: case 0x15:
        u.itop=u.itops; vu::run(imm*8u); break;
    case 0x17:
        u.itop=u.itops; vu::run(vu::tpc()); break;
    case 0x4A: {
        std::uint8_t *code = g_vu0_code;
        constexpr std::uint32_t size = 4096;
        const auto pages = vu::upload_program(code, size, cmd, data);
        if (pages) vu::code_changed_pages(pages);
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
        interrupt(u, op);
        hw::intc_raise(4u + static_cast<unsigned>(unit));
    }
}

std::size_t run(int unit, const std::uint32_t *words, std::size_t count) {
    Unit &u = g_units[unit];
    return decode(u, unit, words, count, [unit](std::uint32_t cmd) {
        const auto op=(cmd>>24)&0x7fu;
        if (op==0x50 || op==0x51)
            graphics_sync::retired_transfer(graphics_sync::Port::vif_direct,(cmd&0xffffu) ? cmd&0xffffu : 65536u);
        if (unit == 1 && (op == 0x14 || op == 0x15 || op == 0x17 ||
                op == 0x4a || (op & 0x60u) == 0x60u))
            retired_geometry_command(cmd);
    }, [&](auto cmd, auto data, auto, auto) { execute(unit, cmd, data, u); });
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
    feed(u, words, count, [&](auto p, auto n, auto) { return run(unit, p, n); });
}

void transfer(int unit, const std::uint8_t *data, std::uint32_t qwc) {
    transfer_words(unit, reinterpret_cast<const std::uint32_t *>(data), qwc * 4);
}

bool stalled(int unit) { return fifo_full(state(unit), unit); }

std::uint32_t read(int unit, std::uint32_t reg) {
    return read_register(state(unit), unit, reg, false);
}

void write(int unit, std::uint32_t reg, std::uint32_t value) {
    Unit &u = state(unit);
    write_register(u, unit, reg, value, [&] {
        process_pending(u, [&](auto p, auto n) { return run(unit, p, n); });
        if (!stalled(unit)) dmac::resume(unit);
    });
}

}

namespace ps2::vif {

void state(ps2::state::Stream &s) {
    s.tag("vif");
    for (Unit &u : g_units) serialize_unit(s, u);
}

}
