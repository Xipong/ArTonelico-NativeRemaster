#include "at1/event.hpp"
#include "at1_event_state.hpp"
#include "at1_event_script.hpp"
#include "at1_event_vm.hpp"
#include "at1_screen_material_source.hpp"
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
#include "event_executor_entries.inc"
constexpr unsigned first = 0x195104, secondary = 0x1953a4, resume = 0x1951a0;
constexpr unsigned context = 0x1201000, source = 0x1301000, stack = 0x1401000;
constexpr unsigned mounted = 0x1001000, nested = 0x1302000;
constexpr unsigned cancel = 0x00adea30, actor = 0x1601000, done = 0x1602000;
constexpr unsigned suspended = 0x1603000;
constexpr unsigned op(unsigned code) { return event::opcode_base + code; }
unsigned input_calls{}, text_calls{}, frame_calls{}, dialogue_calls{}, actor_calls{}, waits{}, choices{};
unsigned thread_id{1}, blocked{}, wait_argument{}, read_count{};
bool trigger_skip{}, nested_dialogue{};
std::vector<unsigned> effects;
std::vector<std::uint8_t> member;
bool testing_wait{};
unsigned authored_frame{};
std::vector<std::array<std::uint64_t, 4>> presentation;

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

void embedded_deferred_reads() {
    constexpr auto end=event::stream_end;
    unsigned required=0,after=0;
    install(source,{op(0x057),0,end,0});
    st32(context+8,source);
    defer_ram_write(source+4,1,[&](std::uint8_t *out) {*out=5;++required;});
    defer_ram_write(source+12,1,[&](std::uint8_t *out) {*out=0x71;++after;});
    auto linker=make(source,0x195b10);
    at1_event_vm::link_labels(linker);
    check(required==1 && after==0 && linker.r[2].d[0]==3 &&
          at1_event_vm::label_target(context,5)==0,
          "linker did not observe exactly through its embedded terminator");

    event::Program decoded{};
    check(at1_event_vm::embedded_execution(source,decoded) && decoded.labels.entries[5]==0 &&
          decoded.instructions.size()==2 && decoded.instructions[0].operands[0]==5 && after==0,
          "embedded decoder observed beyond its terminator");
    check(ld8(source+12)==0x71 && after==1,"embedded decode lost a later write");

    install(source,{event::first_variable,0,0});
    st32(context+23276,0x31);
    st32(stack+16,0);
    after=0;
    defer_ram_write(source+4,4,[&](std::uint8_t *out) {std::memcpy(out,&end,4);++required;});
    defer_ram_write(source+8,1,[&](std::uint8_t *out) {*out=0x72;++after;});
    auto substitute=make(source,0x19532c);
    at1_event_vm::substitute_variables(substitute);
    check(required==2 && after==0 && ld32(source)==0x31 && ld32(source+4)==end &&
          substitute.pc==0x19532c && substitute.budget==1'000'000-28,
          "substitution changed visible source operands or virtual timing");
    check(ld8(source+8)==0x72 && after==1,"substitution lost a later write");
    at1_event_vm::reset();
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

bool screen_draw(Cpu&, const screen_source::Draw& draw) {
    const auto& a = draw.vertices[0];
    const auto& b = draw.vertices[1];
    presentation.push_back({1, std::uint64_t(a.x) << 32 | a.y,
                            std::uint64_t(b.x) << 32 | b.y, a.rgba});
    return true;
}

bool screen_material(Cpu&, const scene_source::WorldMaterial& material) {
    presentation.push_back({2, material.values.contexts[0].blend_value, 0, 0});
    return true;
}

void read_oracle_service(Cpu& cpu) {
    const auto pc = cpu.pc;
    switch (pc) {
    case 0x10ecdc:
        screen_material_source::publish_blend(cpu, 0, cpu.r[5].w[0], cpu.r[6].w[0]);
        break;
    case 0x3d25e8: {
        const auto value = std::clamp(double(std::bit_cast<float>(cpu.f[12])), 0.0, double(UINT32_MAX));
        set32(cpu.r[2], static_cast<std::uint32_t>(value));
        break;
    }
    case 0x146a08:
    case 0x146a30:
        check(cpu.r[4].w[0] == 21, "wait cue did not acknowledge the authored input");
        presentation.push_back({3, pc, 0, 0});
        break;
    case 0x1afae0:
    case 0x153750:
        set32(cpu.r[2], authored_frame < 3);
        break;
    case 0x1af104:
        set32(cpu.r[2], actor);
        break;
    case 0x198550:
        set32(cpu.r[2], authored_frame >= 3);
        break;
    case 0x1988b0:
        set32(cpu.r[2], UINT32_MAX);
        break;
    case 0x1987e0:
    case 0x1995ec:
    case 0x106b50:
    case 0x10682c:
    case 0x119060:
    case 0x13e918:
        presentation.push_back({3, pc, 0, 0});
        break;
    default:
        set32(cpu.r[2], 0);
    }
    cpu.pc = cpu.r[31].w[0];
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
std::uint64_t slow_ld64(std::uint32_t) { throw std::runtime_error("unexpected event long read"); }
void slow_ld128(std::uint32_t, Reg128&) { throw std::runtime_error("unexpected event vector read"); }
void slow_st64(std::uint32_t, std::uint64_t) { throw std::runtime_error("unexpected event long write"); }
void slow_st128(std::uint32_t, const Reg128&) { throw std::runtime_error("unexpected event vector write"); }
void breakpoint(Cpu&, std::uint32_t) { throw std::runtime_error("unexpected event trap"); }
bool preempt(Cpu &) { return true; }
int kernel::current_thread() { return thread_id; }
std::uint64_t disc::mount_revision() { return 1; }
disc::AssetBytes disc::named_resource(std::string_view path, std::size_t limit) {
    check(path == "Event/117.evd" && member.size() <= limit, "unexpected retail member");
    ++read_count;
    return std::make_shared<const std::vector<std::uint8_t>>(member);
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
    case 0x1af104:
        if (testing_wait) { c.pc = target; read_oracle_service(c); return; }
        ++waits;
        wait_argument = c.r[4].w[0];
        st64(actor + 272, waits == 1 ? 256u : 0u);
        set32(c.r[2], actor);
        break;
    case 0x18cdf0:
        ++dialogue_calls;
        check(c.r[4].w[0] == context && c.r[5].w[0] == 0 &&
              c.r[6].w[0] == 17 && c.r[7].w[0] == 19, "wrong dialogue service operands");
        if (nested_dialogue) {
            nested_dialogue = false;
            set32(c.r[5], nested);
            execute_event(c, first, depth + 1);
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
        if (testing_wait) { c.pc = target; read_oracle_service(c); return; }
        throw std::runtime_error("unexpected event dependency");
    }
    c.pc = ret;
}
}

#include "event_wait_oracle.inc"

namespace {

void all_event_waits(const std::filesystem::path& directory) {
    const std::span widths(g_ram + 0x73abb0, event::opcode_width_entries * 4);
    std::array<unsigned, 18> kinds{};
    unsigned files{};
    for (const auto& file : std::filesystem::directory_iterator(directory)) {
        if (file.path().extension() != ".evd") continue;
        const auto payload = read(file.path());
        const auto decoded = event::parse(payload);
        ++files;
        for (const auto stream : decoded.streams) {
            if (!stream.words) continue;
            const std::span script(payload.data() + stream.offset, std::size_t(stream.words) * 4);
            for (const auto& instruction : event::decode(script, widths).instructions) {
                if (instruction.kind != event::CommandKind::wait) continue;
                check(instruction.operands[0] < kinds.size(), "unrecognized retail wait");
                ++kinds[instruction.operands[0]];
            }
        }
    }
    constexpr std::array<unsigned, 18> original{
        23506, 1897, 4191, 0, 49, 235, 1914, 0, 223, 0, 0, 0, 0, 0, 0, 0, 0, 6};
    check(files == 976 && kinds == original, "campaign wait coverage differs from the original EVD corpus");
}

void environment_step(unsigned attempt) {
    authored_frame = attempt;
    st32(cancel, attempt >= 3 ? 0x6000 : 0);
    st32(0xc3ee2cu, attempt < 3);
    st8(0x573fe4u, attempt < 3);
    st32(0x573ffcu, 1);
    st32(0x573fe0u, 5);
    st64(actor + 272, attempt < 3 ? 256u : 0u);
    st64(actor + 208, attempt >= 3 ? 1ull << 32 : 0u);
    st32(0xd0e274u, attempt < 3 ? 0x3f800000u : 0u);
    st32(0xd0e284u, 0);
    constexpr unsigned item = 0x1611000;
    st16(context + 19408 + 2 * 12, 0);
    st32(0xa7a7c4u, item);
    st32(item, attempt < 3);
    st8(context + 21380, 1);
    st16(context + 21382, attempt < 3);
    st8(context + 1151, attempt < 3);
    st8(0xd086d8u, attempt < 3);
    at1_event_vm::set_field_mode(attempt < 3);
}

void wait_cases() {
    testing_wait = true;
    for (unsigned kind = 0; kind < 20; ++kind) {
        for (const unsigned argument : {0u, 1u, 3u, 12u, 0x8000u, 0xffffu}) {
            if ((kind == 11 || kind == 12) && argument != 12) continue;
            at1_event_vm::reset();
            at1_event_vm::begin_context(context);
            st16(context + 1112, 0);
            st8(context + 1111, 0);
            install(source, {op(0xf0), kind, argument, op(0x3f)});
            auto candidate = make(source);
            for (unsigned attempt = 0; attempt < 6; ++attempt) {
                environment_step(attempt);
                st8(context + 981, 0);
                auto original = make(source);
                set32(original.r[5], kind);
                set32(original.r[6], argument);
                original.pc = 0x18c110;
                presentation.clear();
                retail_wait::run(original);
                check(original.pc == done, "authored predicate did not return");
                const auto expected = original.r[2].w[0] != 0;
                const auto cue = ld8(context + 981);
                const auto callbacks = presentation;

                st8(context + 981, 0);
                blocked = 0x18b828;
                presentation.clear();
                execute_event(candidate, attempt ? resume : first, 0);
                if (candidate.pc != (expected ? done : suspended) ||
                    (!expected && ld8(context + 981) != cue) || presentation != callbacks) {
                    throw std::runtime_error("EVD readiness or effects differed for mode " + std::to_string(kind) +
                                             ", argument " + std::to_string(argument) +
                                             ", attempt " + std::to_string(attempt));
                }
                if (expected) break;
                if (attempt == 1) roundtrip();
            }
        }
    }
    at1_event_vm::reset();
    testing_wait = false;
    blocked = 0;
    st32(cancel, 0);
}

void activate_overlay(bool installed, at1_event_vm::OverlayLayer layer, std::uint32_t color_or_value,
                      std::uint32_t duration, bool colored) {
    auto cpu = make(source);
    set32(cpu.r[4], context + 836 + 48 * unsigned(layer));
    set32(cpu.r[5], color_or_value);
    set32(cpu.r[6], duration);
    if (colored) {
        set32(cpu.r[6], 20);
        set32(cpu.r[7], 10);
        set32(cpu.r[8], 127);
        set32(cpu.r[9], duration);
    }
    cpu.pc = colored ? 0x130ecc : 0x131220;
    if (installed) at1_event_vm::start_overlay(cpu, context, layer, colored);
    else retail_wait::run(cpu);
}

void init_overlays(bool installed) {
    using Layer = at1_event_vm::OverlayLayer;
    at1_event_vm::reset();
    at1_event_vm::begin_context(context);
    std::memset(g_ram + context, 0, 23300);
    st8(0x1009000 - 25737, 0);
    st8(context + 1148, 1);
    for (unsigned layer = 0; layer < 3; ++layer) {
        auto cpu = make(source);
        set32(cpu.r[4], context + 836 + 48 * layer);
        cpu.pc = 0x130e74;
        if (!installed) retail_wait::run(cpu);
    }
    activate_overlay(installed, Layer::foreground, std::uint32_t(-40), 4, false);
    activate_overlay(installed, Layer::world, 50, 5, true);
    activate_overlay(installed, Layer::background, 40, 4, false);
}

void render_world(bool installed) {
    auto cpu = make(source);
    set32(cpu.r[4], 0xade9c0);
    set32(cpu.r[5], context);
    set32(cpu.r[28], 0x1009000);
    cpu.pc = 0x18b828;
    if (installed) native_world::run(cpu);
    else retail_wait::run(cpu);
    check(cpu.pc == done, "world update did not return to the event");
}

auto overlays(bool installed) {
    init_overlays(installed);
    presentation.clear();
    for (unsigned tick = 0; tick < 13; ++tick) {
        presentation.push_back({4, tick, 0, 0});
        render_world(installed);
    }
    return presentation;
}

unsigned ordered_wakes(bool installed) {
    init_overlays(installed);
    install(source, {op(0xf0), 2, 0, op(0xf0), 17, 0, op(0xf0), 0, 3, op(0x03f)});
    constexpr std::array<unsigned, 3> kinds{2u, 17u, 0u};
    constexpr std::array<unsigned, 3> args{0u, 0u, 3u};
    unsigned wait{};
    auto native = make(source);
    presentation.clear();
    for (unsigned frame = 0; frame < 16; ++frame) {
        const auto transitioning = frame < 8;
        st8(0xd086d8u, transitioning);
        at1_event_vm::set_field_mode(transitioning);
        // Delay one overlay after the earlier author has finished it, then
        // let the actual phase publish the second completion to the waiter.
        if (frame == 4) activate_overlay(installed, at1_event_vm::OverlayLayer::background, 42, 1, false);
        if (installed) {
            blocked = 0x18b828;
            execute_event(native, frame ? resume : first, 0);
            if (native.pc == done) return frame;
            check(native.pc == suspended, "native event woke outside the game phase");
            if (frame == 4 || frame == 7) roundtrip();
        } else {
            for (; wait < kinds.size(); ++wait) {
                auto reference = make(source);
                set32(reference.r[5], kinds[wait]);
                set32(reference.r[6], args[wait]);
                reference.pc = 0x18c110;
                retail_wait::run(reference);
                if (!reference.r[2].w[0]) break;
            }
            if (wait == kinds.size()) return frame;
        }
        presentation.push_back({4, frame, 0, 0});
        render_world(installed);
    }
    throw std::runtime_error("ordered waits never woke");
}
}

int main(int argc, char **argv) {
    try {
        check(argc == 3, "missing retail ELF and installed event inputs");
        const auto elf = read(argv[1]);
        copy_to_ram(0x73abb0, elf.data() + 0x73abb0 - 0xff000, event::opcode_width_entries * 4);
        for (const auto [address, length] : {std::pair{0xa09cacu, 72u}, {0xa76f98u, 24u}, {0x94b1e0u, 252u}}) {
            copy_to_ram(address, elf.data() + address - 0xff000, length);
        }
        const bool campaign = std::string_view(argv[2]) != "--embedded";
        if (campaign) all_event_waits(argv[2]);
        embedded_deferred_reads();
        // Compare both the EVD decision and the ABI seen by other retail callers.
        for (auto busy : {0u, 256u})
            for (auto action : {0u, 6u, 0xffu})
                for (auto state : {0u, 1u, 8u, 0xffu})
                    for (unsigned mode=0; mode<8; ++mode) {
                        auto expected=make(source);
                        set32(expected.r[4],actor);
                        set32(expected.r[14],0xab);
                        set32(expected.r[15],0xcd);
                        st64(actor+272,busy);
                        st8(actor+225,action); st8(actor+236,state);
                        st64(actor+416,(1ull<<48) | (mode<<1));
                        auto actual=expected;
                        expected.pc=0x1b447c;
                        retail_wait::run(expected);
                        at1_event_vm::actor_motion_pending(actual);
                        check(expected.r[2].d[0]==actual.r[2].d[0] &&
                              expected.r[14].d[0]==actual.r[14].d[0] && expected.r[15].d[0]==actual.r[15].d[0] &&
                              expected.budget==actual.budget, "actor motion predicate/ABI differed from the retail leaf");
                    }
        st64(actor+416,0);
        screen_source::submit.store(&screen_draw);
        screen_source::submit_material.store(&screen_material);
        wait_cases();
        const auto reference_frames = overlays(false);
        const auto candidate_frames = overlays(true);
        const auto [source_effect, native_effect] = std::mismatch(
            reference_frames.begin(), reference_frames.end(), candidate_frames.begin(), candidate_frames.end());
        if (reference_frames != candidate_frames) {
            std::cerr << "source/native phase outputs " << reference_frames.size() << " / "
                      << candidate_frames.size() << ", first difference " << source_effect - reference_frames.begin();
            if (source_effect != reference_frames.end()) {
                for (auto value : *source_effect) std::cerr << ' ' << std::hex << value;
            }
            if (native_effect != candidate_frames.end()) {
                std::cerr << " /";
                for (auto value : *native_effect) std::cerr << ' ' << std::hex << value;
            }
            std::cerr << '\n';
        }
        check(reference_frames == candidate_frames, "overlay compositing changed across source update phases");
        const auto reference_wake = ordered_wakes(false);
        const auto reference_phases = presentation;
        check(reference_wake == ordered_wakes(true) && reference_phases == presentation,
              "resumed EVD at a different world boundary");
        blocked = 0;
        at1_event_vm::reset();
        std::memset(g_ram + context, 0, 23300);

        install(source, {op(0x05e),17,19, op(0x0f0),6,2, op(0x0d0),5,2,
                         op(0x057),6, op(0x0d3),6, op(0x057),7, op(0x031),81, op(0x058), op(0x03f)});
        install(nested, {op(0x031),17, op(0x03f)});
        st32(context + 8, source);
        auto linker = make(source, 0x195b10);
        at1_event_vm::link_labels(linker);
        check(at1_event_vm::label_target(context, 6) == 9 && at1_event_vm::label_target(context, 7) == 13 &&
              at1_event_vm::label_target(context, 49) == UINT32_MAX, "event choice labels were linked incorrectly");
        at1_event_vm::set_branch_selector(context, 1);
        fill_ram(context + 1184, 0xac, 50 * 4);
        st32(context + 23272, 0xacedacedu);
        st8(actor, 1);
        nested_dialogue = true;
        blocked = 0x18bdd0;
        auto cpu = make(source);
        execute_event(cpu, first, 0);
        check(cpu.pc == suspended && effects == std::vector<unsigned>{0x031} &&
              frame_calls == 2 && waits == 2 && actor_calls == 2 && dialogue_calls == 1 &&
              wait_argument == 8,
              "frame barriers, embedded dialogue, or dynamic actor resolution changed");
        roundtrip();
        check(at1_event_vm::branch_selector(context) == 1 && at1_event_vm::label_target(context, 7) == 13,
              "checkpoint lost the event branch selector or its target");
        set32(cpu.r[2], UINT32_MAX);  // Choice service resumes with no answer yet.
        execute_event(cpu, resume, 0);
        check(cpu.pc == done && cpu.r[29].w[0] == stack && cpu.r[2].w[0] == 17 &&
              choices == 2 && frame_calls == 5 && effects == std::vector<unsigned>({0x031, 0x031}) &&
              ld32(source + 5 * 4) == 2 && ld8(context + 1118) == 2 &&
              ld32(context + 1184 + 7 * 4) == 0xacacacacu && ld32(context + 23272) == 0xacedacedu,
              "restored choice did not wait, branch, and present on the same script frames");

        install(source, {op(0x031),1, op(0x031),2, op(0x0d8), op(0x031),3, op(0x03f)});
        effects.clear();
        trigger_skip = true;
        cpu = make(source);
        execute_event(cpu, first, 0);
        check(cpu.pc == done && effects == std::vector<unsigned>({0x031, 0x031}) &&
              ld8(context + 1114) == 0, "skip did not skip effects through its authored marker");

        effects.clear();
        st32(cancel, 4);
        cpu = make(source);
        execute_event(cpu, first, 0);
        check(cpu.pc == done && effects.empty(), "cancellation executed a command");
        st32(cancel, 0);

        install(source, {op(0x0f0),0,3, op(0x03f)});
        const auto waits_before = waits;
        const auto ticks_before = frame_calls;
        cpu = make(source);
        execute_event(cpu, first, 0);
        check(cpu.pc == done && frame_calls == ticks_before + 2 && waits == waits_before,
              "duration command did not complete on the third authored frame");

        if (campaign) {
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
            execute_event(cpu, secondary, 0);
            check(cpu.pc == (resume | kUnwind) && effects == std::vector<unsigned>{0x076},
                  "secondary lost first gameplay continuation at a scheduler boundary");
            roundtrip();
            cpu.budget = 1'000'000;
            execute_event(cpu, resume, 0);
            check(cpu.pc == 0x1961b4 && cpu.r[2].w[0] == 4 &&
                  effects == std::vector<unsigned>({0x076, 0x076}) && frame_calls == frame_before && read_count == 1,
                  "secondary repeated an action, drove a primary frame, or reopened the installed resource");

        }
        thread_id = UINT32_MAX;
        cpu = make(0);
        execute_event(cpu, secondary, 0);
        check(cpu.pc == done && cpu.r[2].w[0] == 0 && cpu.budget == 999983,
              "an empty secondary script needs no thread and no frame");
        thread_id = 1;

        install(source, {op(0x031),1, op(0x03f)});
        blocked = 0x191538;
        cpu = make(source);
        execute_event(cpu, first, 0);
        check(cpu.pc == suspended, "fixture did not suspend an effect");
        at1_event_vm::discard_thread(thread_id);
        cpu = make(source);
        execute_event(cpu, first, 0);
        check(cpu.pc == done, "a terminated event survived reuse of its guest stack");
        // Same SP on different EE threads is not the same continuation.
        auto other = make(source);
        blocked = 0x191538;
        execute_event(other, first, 0);
        ++thread_id;
        auto sibling = make(source);
        blocked = 0x191538;
        execute_event(sibling, first, 0);
        check(other.pc == suspended && sibling.pc == suspended, "contexts did not suspend independently");
        roundtrip();
        at1_event_vm::discard_thread(thread_id - 1);
        set32(sibling.r[2], 2);
        execute_event(sibling, resume, 0);
        check(sibling.pc == done, "discarding another thread removed its sibling");
        std::cout << (campaign ? "976 retail EVD files; " : "embedded streams; ")
                  << "wait predicates, overlay phases, ordered wake and restored state passed\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
