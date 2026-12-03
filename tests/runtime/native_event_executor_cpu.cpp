#include "at1/event.hpp"
#include "at1_event_script.hpp"
#include "at1_event_vm.hpp"
#include "kernel.hpp"
#include "ps2/disc.hpp"
#include "ps2/generated.hpp"
#include "ps2/state.hpp"
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
using namespace ps2;
namespace event = ::at1::event;
constexpr unsigned first = 0x195104, secondary = 0x1953a4, resume = 0x1951a0;
constexpr unsigned context = 0x1201000, source = 0x1301000, stack = 0x1401000;
constexpr unsigned mounted = 0x1001000, nested = 0x1302000;
constexpr unsigned cancel = 0x00adea30, actor = 0x1601000, done = 0x1602000;
constexpr unsigned suspended = 0x1603000;
constexpr unsigned op(unsigned code) { return event::opcode_base + code; }
unsigned input_calls{}, text_calls{}, frame_calls{}, dialogue_calls{}, actor_calls{}, waits{}, choices{};
unsigned thread_id{1}, blocked{}, wait_type{}, wait_argument{}, read_count{};
bool trigger_skip{}, nested_dialogue{};
std::vector<unsigned> effects;
std::vector<std::uint8_t> member;

void check(bool good, const char *why) {
    if (!good) throw std::runtime_error(why);
}

void install(unsigned address, std::initializer_list<unsigned> words) {
    for (const auto word : words) {
        st32(address, word);
        address += 4;
    }
}

Cpu make(unsigned address, unsigned ret = done) {
    Cpu cpu{};
    cpu.budget = 1'000'000;
    set32(cpu.r[4], context);
    set32(cpu.r[5], address);
    set32(cpu.r[29], stack);
    set32(cpu.r[31], ret);
    return cpu;
}

void roundtrip() {
    state::Writer output;
    at1_event_vm::state(output);
    at1_event_vm::reset();
    state::Reader input(output.out.data(), output.out.size());
    at1_event_vm::state(input);
}

std::vector<std::uint8_t> read(const std::filesystem::path &path) {
    std::ifstream input(path, std::ios::binary);
    check(bool(input), "missing retail source");
    return {std::istreambuf_iterator<char>(input), {}};
}
}

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{};
alignas(16) std::uint8_t g_spr[kScratchpadSize]{};
std::uint8_t slow_ld8(std::uint32_t) { throw std::runtime_error("unexpected event byte read"); }
std::uint16_t slow_ld16(std::uint32_t) { throw std::runtime_error("unexpected event halfword read"); }
std::uint32_t slow_ld32(std::uint32_t) { throw std::runtime_error("unexpected event word read"); }
void slow_st8(std::uint32_t, std::uint8_t) { throw std::runtime_error("unexpected event byte write"); }
void slow_st16(std::uint32_t, std::uint16_t) { throw std::runtime_error("unexpected event halfword write"); }
void slow_st32(std::uint32_t, std::uint32_t) { throw std::runtime_error("unexpected event word write"); }
bool preempt(Cpu &) { return true; }
int kernel::current_thread() { return thread_id; }
std::uint64_t disc::mount_revision() { return 1; }
std::uint32_t disc::named_resource(std::string_view path, std::size_t limit, std::vector<std::uint8_t> *out) {
    check(path == "Event/117.evd" && member.size() <= limit, "unexpected retail member");
    *out = member;
    ++read_count;
    return static_cast<unsigned>(member.size());
}

void call(Cpu &c, std::uint32_t target, std::uint32_t depth) {
    const auto ret = c.r[31].w[0];
    check(ret == resume, "event service completion has no native owner");
    if (target == blocked) {
        blocked = 0;
        c.pc = suspended;
        return;
    }
    switch (target) {
    case 0x107e4c:
        ++input_calls;
        break;
    case 0x13eaa8:
        ++text_calls;
        set32(c.r[2], 2);
        break;
    case 0x18b828:
        ++frame_calls;
        break;
    case 0x185d18:
        ++actor_calls;
        check(c.r[4].w[0] == 2, "wrong dynamic actor object");
        set32(c.r[2], actor);
        break;
    case 0x18c110:
        ++waits;
        wait_type = c.r[5].w[0];
        wait_argument = c.r[6].w[0];
        set32(c.r[2], waits > 1 ? 1 : 0);
        break;
    case 0x18cdf0:
        ++dialogue_calls;
        check(c.r[4].w[0] == context && c.r[5].w[0] == 0 &&
              c.r[6].w[0] == 17 && c.r[7].w[0] == 19, "wrong dialogue service operands");
        if (nested_dialogue) {
            nested_dialogue = false;
            set32(c.r[5], nested);
            at1_event_vm::run(c, first, depth + 1);
            check(c.pc == ret, "embedded child did not retire to its caller");
        }
        set32(c.r[2], 1);
        break;
    case 0x18bdd0:
        ++choices;
        check(c.r[4].w[0] == context && c.r[5].w[0] == 2 && c.r[6].w[0] == 1,
              "wrong choice presentation operands");
        set32(c.r[2], choices > 1 ? 1u : UINT32_MAX);
        break;
    case 0x191538:
    case 0x18d078: {
        const auto cursor = c.r[6].w[0];
        const auto instruction = ld32(c.r[5].w[0] + cursor * 4) - event::opcode_base;
        effects.push_back(instruction);
        if (trigger_skip) {
            st8(context + 1114, 1);
            trigger_skip = false;
        }
        set32(c.r[2], cursor + ld32(0x73abb0 + instruction * 4));
        break;
    }
    default:
        throw std::runtime_error("unexpected event dependency");
    }
    c.pc = ret;
}
}

int main(int argc, char **argv) {
    try {
        check(argc == 3, "missing retail ELF and installed event inputs");
        const auto elf = read(argv[1]);
        copy_to_ram(0x73abb0, elf.data() + 0x73abb0 - 0xff000, event::opcode_width_entries * 4);

        install(source, {op(0x05e),17,19, op(0x0f0),6,2, op(0x0d0),5,2,
                         op(0x057),6, op(0x0d3),6, op(0x057),7, op(0x031),81, op(0x058), op(0x03f)});
        install(nested, {op(0x031),17, op(0x03f)});
        st32(context + 1184 + 6 * 4, 9);
        st32(context + 1184 + 7 * 4, 13);
        st32(context + 23272, 1);
        st8(actor, 1);
        nested_dialogue = true;
        blocked = 0x18bdd0;
        auto cpu = make(source);
        at1_event_vm::run(cpu, first, 0);
        check(cpu.pc == suspended && effects == std::vector<unsigned>{0x031} &&
              frame_calls == 2 && waits == 2 && actor_calls == 2 && dialogue_calls == 1 &&
              wait_type == 6 && wait_argument == 8,
              "frame barriers, embedded dialogue, or dynamic actor resolution changed");
        roundtrip();
        set32(cpu.r[2], UINT32_MAX);  // Choice service resumes with no answer yet.
        at1_event_vm::run(cpu, resume, 0);
        check(cpu.pc == done && cpu.r[29].w[0] == stack && cpu.r[2].w[0] == 17 &&
              choices == 2 && frame_calls == 5 && effects == std::vector<unsigned>({0x031, 0x031}) &&
              ld32(source + 5 * 4) == 2 && ld8(context + 1118) == 2,
              "restored choice did not wait, branch, and present on the same script frames");

        install(source, {op(0x031),1, op(0x031),2, op(0x0d8), op(0x031),3, op(0x03f)});
        effects.clear();
        trigger_skip = true;
        cpu = make(source);
        at1_event_vm::run(cpu, first, 0);
        check(cpu.pc == done && effects == std::vector<unsigned>({0x031, 0x031}) &&
              ld8(context + 1114) == 0, "skip did not skip effects through its authored marker");

        effects.clear();
        st32(cancel, 4);
        cpu = make(source);
        at1_event_vm::run(cpu, first, 0);
        check(cpu.pc == done && effects.empty(), "cancellation executed a command");
        st32(cancel, 0);

        install(source, {op(0x0f0),0,3, op(0x03f)});
        const auto waits_before = waits;
        const auto ticks_before = frame_calls;
        cpu = make(source);
        at1_event_vm::run(cpu, first, 0);
        check(cpu.pc == done && frame_calls == ticks_before + 2 && waits == waits_before &&
              ld8(context + 1111) == 0 && ld16(context + 1112) == 0,
              "duration command did not complete on the third authored frame");

        member = read(std::filesystem::path(argv[2]) / "117.evd");
        auto loading = make(source);
        set32(loading.r[4], 117);
        set32(loading.r[16], mounted);
        set32(loading.r[18], context);
        st32(context + 4, 0x1501000);
        st16(context + 1440, 117);
        check(at1_event::load(loading) && read_count == 1, "failed to publish named event");
        effects.clear();
        const auto frame_before = frame_calls;
        cpu = make(ld32(context + 12), 0x1961b4);
        cpu.budget = 0;
        at1_event_vm::run(cpu, secondary, 0);
        check(cpu.pc == (resume | kUnwind) && effects == std::vector<unsigned>{0x076},
              "secondary lost first gameplay continuation at a scheduler boundary");
        roundtrip();
        cpu.budget = 1'000'000;
        at1_event_vm::run(cpu, resume, 0);
        check(cpu.pc == 0x1961b4 && cpu.r[2].w[0] == 4 &&
              effects == std::vector<unsigned>({0x076, 0x076}) && frame_calls == frame_before && read_count == 1,
              "secondary repeated an action, drove a primary frame, or reopened the installed resource");

        cpu = make(0);
        at1_event_vm::run(cpu, secondary, 0);
        check(cpu.pc == done && cpu.r[2].w[0] == 0, "null secondary must complete");

        install(source, {op(0x031),1, op(0x03f)});
        blocked = 0x191538;
        cpu = make(source);
        at1_event_vm::run(cpu, first, 0);
        check(cpu.pc == suspended, "fixture did not suspend an effect");
        at1_event_vm::discard_thread(thread_id);
        cpu = make(source);
        at1_event_vm::run(cpu, first, 0);
        check(cpu.pc == done, "a terminated event survived reuse of its guest stack");
        std::cout << "event execution preserved frames, choices, dialogue, skip/cancel, nested state, and mounted secondary return\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
