#include "ps2/generated.hpp"
#include "ps2/os.hpp"
#include "ps2/system.hpp"
#include "dispatch_cache.hpp"

#include <algorithm>
#include <bit>
#include <cstdio>
#include <fstream>
#include <set>
#include <string>
#include <vector>

namespace ps2 {

namespace {

// Keep the main executable's dense slot directory separate from mutable
// overlay lookup. A slot owns its hot metadata instead of pointing to a row.
std::vector<UnitInfo> g_index;
std::size_t g_slot_count = 0;
std::uint32_t g_origin = 0;
unsigned g_unit_shift = 0;
std::uint32_t g_unit_divisor = 0; // only for non-power-of-two inventories
std::set<std::uint32_t> g_misses;
std::set<std::string> g_module_misses;

// The inventory is replaced as a unit. Matching windows point into it until
// the next registration or instruction cache invalidation.
std::vector<ModuleInfo> g_modules;
std::vector<const ModuleInfo *> g_instances;

bool loaded(const ModuleInfo &m) {
    for (std::uint32_t k = 0; k < m.check_count; ++k)
        if (ld32(m.fixed_base + m.checks[2 * k]) != m.checks[2 * k + 1]) return false;
    return true;
}

// The word a call checks turns with each call, so every translated code word
// is proven again within check_count calls: one word per call keeps calls
// cheap while even a one word change of the image is caught in time.
std::uint32_t g_spot_cursor = 0;

bool in_place(const ModuleInfo &m) {
    static const bool full = std::getenv("PS2_WINDOW_FULL") != nullptr;
    if (full) return loaded(m);
    if (!m.check_count) return true;
    const std::uint32_t c = g_spot_cursor++ % m.check_count;
    return ld32(m.fixed_base + m.checks[2 * c]) == m.checks[2 * c + 1];
}

const UnitInfo *module_unit(const ModuleInfo &m, std::uint32_t offset) {
    for (std::uint32_t k = 0; k < m.count; ++k)
        if (offset - m.units[k].base < m.units[k].size) return &m.units[k];
    return nullptr;
}

// The translated code of a module at pc: its unit and the entry number there, zero when the module does not have that entry.
std::uint16_t module_entry(const ModuleInfo &m, std::uint32_t pc, const UnitInfo *&unit) {
    unit = module_unit(m, pc - m.fixed_base);
    return unit ? unit->entries[(pc - m.fixed_base - unit->base) >> 2] : 0;
}

// Find the first authenticated precompiled module covering this call.
// Different captured contents of one code window share its fixed address.
const ModuleInfo *instance_for(std::uint32_t pc, bool needs_entry = false) {
    const UnitInfo *unit = nullptr;
    for (auto it = g_instances.begin(); it != g_instances.end();) {
        const auto *module = *it;
        if (pc - module->fixed_base < module->size) {
            if (!in_place(*module)) {
                it = g_instances.erase(it);
                continue;
            }
            if (!needs_entry || module_entry(*module, pc, unit)) return module;
        }
        ++it;
    }
    if (pc >= kRamSize) return nullptr;
    for (const auto &module : g_modules) {
        if (pc - module.fixed_base >= module.size ||
            std::find(g_instances.begin(), g_instances.end(), &module) != g_instances.end() ||
            !loaded(module)) continue;
        g_instances.push_back(&module);
        if (!needs_entry || module_entry(module, pc, unit)) return &module;
    }
    return nullptr;
}

const UnitInfo *unit_for(std::uint32_t pc) {
    if (pc < g_origin) return nullptr;
    const std::uint32_t offset = pc - g_origin;
    std::uint32_t slot = offset >> g_unit_shift;
    if (g_unit_divisor) [[unlikely]] slot = offset / g_unit_divisor;
    return slot < g_slot_count ? &g_index[slot] : nullptr;
}

void record_miss(std::uint32_t pc) {
    if (const ModuleInfo *m = instance_for(pc)) {
        char token[96];
        std::snprintf(token, sizeof token, "%s:%x", m->name, pc - m->fixed_base);
        if (!g_module_misses.insert(token).second || g_options.misses_path.empty()) return;
        std::ofstream(os::path(g_options.misses_path), std::ios::app | std::ios::binary) << token << "\n";
        return;
    }
    if (!g_misses.insert(pc).second || g_options.misses_path.empty()) return;
    std::ofstream out(os::path(g_options.misses_path), std::ios::app | std::ios::binary);
    out << std::hex << pc << "\n";
}

[[gnu::cold, gnu::noinline]] void dispatch_non_main(Cpu &c, std::uint32_t pc, std::uint32_t depth) {
    if (const ModuleInfo *m = instance_for(pc, true)) {
        const std::uint32_t base = m->fixed_base;
        const UnitInfo *mu = nullptr;
        const std::uint16_t entry = module_entry(*m, pc, mu);
        c.base = base;
        mu->function(c, entry, depth);
        return;
    }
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
    if (!count) {
        g_index.clear();
        g_slot_count = 0;
        return;
    }
    std::vector<UnitInfo> sorted(units, units + count);
    std::sort(sorted.begin(), sorted.end(), [](const UnitInfo &a, const UnitInfo &b) { return a.base < b.base; });
    g_origin = sorted.front().base;
    const std::uint32_t stride = sorted.front().size;
    // The AOT generator's Layout uses 1u << unit_bits. Resolve that stride
    // only at registration, without locking the runtime to a specific build.
    g_unit_shift = std::has_single_bit(stride) ? std::countr_zero(stride) : 0;
    g_unit_divisor = std::has_single_bit(stride) ? 0 : stride;
    g_slot_count = (sorted.back().base - g_origin) / stride + std::size_t{1};
    g_index.assign(g_slot_count, {});
    for (const UnitInfo &u : sorted) g_index[(u.base - g_origin) / stride] = u;
}

void register_modules(const ModuleInfo *modules, std::uint32_t count) {
    g_modules.assign(modules, modules + count);
    g_instances.clear();
}

void invalidate_window_instances() { g_instances.clear(); }

bool window_module_in_place(std::uint32_t pc) { return instance_for(pc) != nullptr; }

bool has_code(std::uint32_t pc) {
    const UnitInfo *u = unit_for(pc);
    if (u && u->entries && u->entries[(pc - u->base) >> 2] != 0) return true;
    return instance_for(pc, true) != nullptr;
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
    dispatch_non_main(c, pc, depth);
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

