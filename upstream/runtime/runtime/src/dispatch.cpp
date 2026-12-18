#include "ps2/generated.hpp"
#include "ps2/os.hpp"
#include "ps2/system.hpp"

#include <span>
#include <bit>
#include <cstdio>
#include <fstream>
#include <set>
#include <string>

namespace ps2 {

namespace {

// The generated directory lives for the lifetime of the program.
std::span<const UnitInfo> g_index;
std::uint32_t g_origin = 0;
unsigned g_unit_shift = 0;
std::set<std::uint32_t> g_misses;

const UnitInfo *unit_for(std::uint32_t pc) {
    if (pc < g_origin) return nullptr;
    const auto slot = (pc - g_origin) >> g_unit_shift;
    return slot < g_index.size() ? &g_index[slot] : nullptr;
}

void record_miss(std::uint32_t pc) {
    if (g_options.misses_path.empty()) return;
    if (!g_misses.insert(pc).second) return;
    std::ofstream out(os::path(g_options.misses_path), std::ios::app | std::ios::binary);
    out << std::hex << pc << "\n";
}

[[gnu::cold, gnu::noinline]] void missing_entry(Cpu &c, std::uint32_t pc) {
    record_miss(pc);
    char reason[64];
    std::snprintf(reason, sizeof reason, "missing code at 0x%08X (ra 0x%08X)", pc, c.r[31].w[0]);
    std::fprintf(stderr, "[ee] no translated code at 0x%08X (ra 0x%08X)\n", pc, c.r[31].w[0]);
    for (int i = 1; i < 32; i += 4)
        std::fprintf(stderr, "[ee]   r%-2d %08X %08X %08X %08X\n", i, c.r[i].w[0], c.r[i + 1].w[0], c.r[i + 2].w[0], i + 3 < 32 ? c.r[i + 3].w[0] : 0u);
    halt(reason);
    c.pc = pc | kUnwind;
}

}

void register_units(const UnitInfo *units, std::uint32_t count) {
    g_index = {units, count};
    if (!count) return;
    g_origin = units->base;
    g_unit_shift = std::countr_zero(units->size);
}

bool has_code(std::uint32_t pc) {
    const UnitInfo *u = unit_for(pc);
    return u && u->entries && u->entries[(pc - u->base) >> 2] != 0;
}

void dispatch(Cpu &c, std::uint32_t, std::uint32_t depth) {
    const std::uint32_t pc = c.pc;
    if (pc & kUnwind) return;
    if (pc == kHandlerReturn || pc == kIdle) return;
    const UnitInfo *u = unit_for(pc);
    if (u && u->entries) {
        if (const std::uint16_t id = u->entries[(pc - u->base) >> 2]) {
            u->function(c, id, depth);
            return;
        }
    }
    missing_entry(c, pc);
}

void call(Cpu &c, std::uint32_t target, std::uint32_t depth) {
    c.pc = target;
    if (depth >= kMaxDepth) return;
    dispatch(c, 0, depth);
}

void bad_entry(Cpu &c, std::uint32_t unit_base) {
    std::fprintf(stderr, "[ee] bad entry into unit 0x%08X for pc 0x%08X\n", unit_base, c.pc);
    halt("bad entry");
    c.pc |= kUnwind;
}

void stop(Cpu &c, std::uint32_t pc, const char *what) {
    std::fprintf(stderr, "[ee] stopped at 0x%08X: %s\n", pc, what);
    halt(what);
    c.pc = pc | kUnwind;
}

void probe(Cpu &c, std::uint32_t pc) {
    std::fprintf(stderr, "[probe] 0x%08X a0 %08X a1 %08X a2 %08X a3 %08X ra %08X v0 %08X\n", pc, c.r[4].w[0], c.r[5].w[0], c.r[6].w[0],
                 c.r[7].w[0], c.r[31].w[0], c.r[2].w[0]);
}

void breakpoint(Cpu &c, std::uint32_t pc) {
    std::fprintf(stderr, "[ee] break at 0x%08X (ra 0x%08X)\n", pc, c.r[31].w[0]);
}

void trap(Cpu &c, std::uint32_t pc) {
    std::fprintf(stderr, "[ee] trap at 0x%08X (ra 0x%08X)\n", pc, c.r[31].w[0]);
}

}

