// Compile the emitted unit slice with the production dispatcher and event consumers.
#include "at1_event_script.hpp"
#include "at1_event_vm.hpp"
#include "ps2/disc.hpp"
#include "ps2/ee_live.hpp"
#include "ps2/mmi.hpp"
#include "ps2/system.hpp"
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
void check(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}
constexpr unsigned raw = 0x1001000, descriptor = 0x1201000, records = 0x1301000;
constexpr unsigned stack = 0x1401000, outer_return = 0x195d20;
constexpr unsigned labels = descriptor + 1184, vars = descriptor + 23276;
constexpr unsigned end_opcode = 0x7ffff03f, label_opcode = 0x7ffff057;
unsigned active_id, size_reads, load_reads, formatted, text_boundaries, desktop_boundaries, guest_vm_paths;
std::vector<std::uint8_t> payload;
std::string path(unsigned id) { return "Event/" + std::to_string(id) + ".evd"; }
}

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{};
alignas(16) std::uint8_t g_spr[kScratchpadSize]{};
Options g_options{};
bool g_watch_on = false;
std::uint32_t g_watch_base = 0, g_watch_end = 0;
void watch_hit(std::uint32_t, std::uint32_t, const char *) { throw std::runtime_error("watch"); }
void halt(const std::string &why) { throw std::runtime_error(why); }
bool ee::live::translate_missing(std::uint32_t) { throw std::runtime_error("missing generated entry"); }
bool preempt(Cpu &) { throw std::runtime_error("unexpected preemption"); }
#define LOAD(n, t) t slow_ld##n(std::uint32_t) { throw std::runtime_error("unexpected MMIO read"); }
#define STORE(n, t) void slow_st##n(std::uint32_t, t) { throw std::runtime_error("unexpected MMIO write"); }
LOAD(8, std::uint8_t) LOAD(16, std::uint16_t) LOAD(32, std::uint32_t) LOAD(64, std::uint64_t)
STORE(8, std::uint8_t) STORE(16, std::uint16_t) STORE(32, std::uint32_t) STORE(64, std::uint64_t)
#undef LOAD
#undef STORE

std::uint32_t disc::named_resource(std::string_view name, std::size_t limit,
                                    std::vector<std::uint8_t> *output) {
    check(name == path(active_id), "wrong named event");
    check(!payload.empty() && payload.size() <= limit, "wrong event extent");
    if (output) { *output = payload; ++load_reads; }
    else ++size_reads;
    return payload.size();
}

namespace at1_text {
// Presentation omitted; observe the shared load prologue and epilogue seams.
bool observe(Cpu &, std::uint32_t pc) {
    check(pc == 0x195d74 || pc == 0x196014, "unexpected text boundary");
    ++text_boundaries;
    return false;
}
}
}

namespace gen {
using namespace ps2;
void unit_00B5(Cpu &c, std::uint32_t entry, std::uint32_t) {
    // Only the external sprintf leaf is substituted, not the generated call,
    // register arguments, frame, return, or the native resource consumer.
    check(entry == 225 && c.r[31].w[0] == 0x195d40 && c.r[6].d[0] == active_id,
          "event formatter call ABI changed");
    check(c.r[4].w[0] == stack - 304 && c.r[5].w[0] == 0xa0a750,
          "event formatter destination/format changed");
    const auto name = path(active_id);
    std::memcpy(g_ram + c.r[4].w[0], name.c_str(), name.size() + 1);
    set32(c.r[2], name.size());
    c.pc = c.r[31].w[0];
    ++formatted;
}
void unit_0000(Cpu &, std::uint32_t, std::uint32_t) {
    throw std::runtime_error("unexpected retail reader/free fallback");
}
void unit_0090(Cpu &, std::uint32_t, std::uint32_t) {
    throw std::runtime_error("unexpected retail reader callback");
}
#include "at1_event_readiness.inc"
}

namespace {
using namespace ps2;
Cpu caller() {
    Cpu c{};
    c.budget = 10000;
    set32(c.r[29], stack);
    set32(c.r[31], outer_return);
    set32(c.r[16], 0x16);
    set32(c.r[17], 0x17);
    set32(c.r[18], 0x18);
    return c;
}

void scenario(unsigned id, unsigned label, bool guest_link) {
    active_id = id;
    payload.clear();
    const auto word = [](unsigned value) {
        for (unsigned i = 0; i < 4; ++i) payload.push_back(value >> (i * 8));
    };
    // One dialogue, both streams, one choice; a variable feeds the primary
    // stream's label operand. This synthetic sequence is not a game script.
    for (unsigned value : {1u, 7u, 0u, 0u, 0u, 0u, 2u, unsigned('D'),
                           3u, label_opcode, 0x7ffffff0u, end_opcode, 1u, end_opcode,
                           1u, 1u, 2u, unsigned('C')}) word(value);
    st32(descriptor + 4, records);
    st32(vars, label);

    auto c = caller();
    set32(c.r[4], id);
    call(c, 0x195d4c, 0);
    check(c.pc == outer_return && c.r[2].d[0] == payload.size() && c.r[29].w[0] == stack,
          "size query did not return to caller with its size/stack");

    c = caller();
    set32(c.r[4], id);
    set32(c.r[5], descriptor);
    set32(c.r[6], raw);
    call(c, 0x195d74, 0);
    check(c.pc == outer_return && c.r[2].d[0] == 1 && c.r[29].w[0] == stack &&
          c.r[16].d[0] == 0x16 && c.r[17].d[0] == 0x17 && c.r[18].d[0] == 0x18,
          "native load missed the original success epilogue or lost caller state");
    check(std::memcmp(g_ram + raw, payload.data(), payload.size()) == 0 &&
          ld32(descriptor) == 1 && ld16(records) == 7 && ld32(records + 20) == raw + 28 &&
          ld16(descriptor + 816) == 1 && ld32(descriptor + 16) == raw + 68 &&
          ld32(descriptor + 20) == 0 && ld32(descriptor + 12) == raw + 52,
          "event descriptor did not publish dialogue, choices and both command streams");

    c = caller();
    const auto stream = ld32(descriptor + 8);
    check(stream == raw + 36 && ld32(stream + 4) == 0x7ffffff0u, "load did not publish primary stream");
    set32(c.r[4], descriptor);
    set32(c.r[5], stream);
    const auto guest_before = guest_vm_paths;
    call(c, 0x194fd0, 0);
    check(c.pc == outer_return && ld32(stream + 4) == label && guest_vm_paths == guest_before,
          "substitution did not take the native return and update the loaded stream");

    c = caller();
    set32(c.r[30], descriptor);
    // Watch mode refuses the native leaf without altering the original AOT
    // instructions; the inactive watch range cannot trip on these writes.
    g_watch_on = guest_link;
    call(c, 0x1960f8, 0);
    g_watch_on = false;
    check(c.pc == 0x196104 && c.r[2].d[0] == 3 && c.budget == 10000 - 3 - 392 &&
          guest_vm_paths == guest_before + unsigned(guest_link),
          "the actual guest caller did not resume after label indexing");
    for (unsigned i = 0; i < 50; ++i)
        check(ld32(labels + i * 4) == (i == label ? 0 : 0xffffffffu),
              "wrong label target or stale label from the previous event");
}
}

int main(int argc, char **argv) try {
    check(argc == 2, "expected pinned retail ELF");
    std::ifstream input(argv[1], std::ios::binary);
    check(bool(input), "missing pinned retail ELF");
    const std::vector<std::uint8_t> elf(std::istreambuf_iterator<char>(input), {});
    check(elf.size() == 9974324, "wrong ELF extent");
    std::memcpy(ps2::g_ram + 0x100000, elf.data() + 0x1000, 9938616);
    ps2::register_units(gen::event_unit, 1);
    scenario(0, 4, false);
    scenario(975, 41, false);
    scenario(0, 4, true);
    check(size_reads == 3 && load_reads == 3 && formatted == 3 && text_boundaries == 6 &&
          desktop_boundaries == 3 && guest_vm_paths == 1,
          "one of the composed routes did not run");
    std::cout << "Event readiness PASS: 3 loads, 3 native substitutions, 2 native links, 1 guest fallback, 3 caller resumptions\n";
} catch (const std::exception &error) {
    std::cerr << path(active_id) << ": " << error.what() << '\n';
    return 1;
}
