#include "at1/event.hpp"
#include "at1_event_script.hpp"
#include "at1_event_vm.hpp"
#include "ps2/disc.hpp"
#include "ps2/generated.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
using namespace ps2;
constexpr unsigned raw = 0x1001000, descriptor = 0x1201000, records = 0x1301000;
constexpr unsigned stack = 0x1401000, labels = descriptor + 1184, vars = descriptor + 23276;
constexpr unsigned campaign_link = 0x196104, campaign_start = 0x196190, substitute_return = 0x19532c;
unsigned active_id{}, installed_reads{}, scheduler_calls{};
std::vector<std::uint8_t> payload;
at1::event::LabelIndex linked_labels;

void check(bool condition, const char *why) {
    if (!condition) throw std::runtime_error(why);
}
}

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{};
alignas(16) std::uint8_t g_spr[kScratchpadSize]{};
std::uint16_t slow_ld16(std::uint32_t) { throw std::runtime_error("unexpected event MMIO halfword read"); }
std::uint32_t slow_ld32(std::uint32_t) { throw std::runtime_error("unexpected event MMIO read"); }
void slow_st8(std::uint32_t, std::uint8_t) { throw std::runtime_error("unexpected event MMIO byte write"); }
void slow_st16(std::uint32_t, std::uint16_t) { throw std::runtime_error("unexpected event MMIO halfword write"); }
void slow_st32(std::uint32_t, std::uint32_t) { throw std::runtime_error("unexpected event MMIO write"); }
bool preempt(Cpu &) { ++scheduler_calls; return true; }
void at1_event_vm::publish_labels(std::uint32_t address, const ::at1::event::LabelIndex &index) {
    check(address == descriptor, "linked labels were published to another event");
    linked_labels = index;
}
std::uint64_t disc::mount_revision() { return 1; }
disc::AssetBytes disc::named_resource(std::string_view path, std::size_t limit) {
    check(path == "Event/" + std::to_string(active_id) + ".evd" && payload.size() <= limit,
          "unexpected installed event read");
    ++installed_reads;
    return std::make_shared<const std::vector<std::uint8_t>>(payload);
}
}

namespace {
#include "at1_event_vm_aot.inc"

std::vector<std::uint8_t> read(const std::filesystem::path &path) {
    std::ifstream input(path, std::ios::binary);
    check(bool(input), "missing installed fixture input");
    return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(input), {});
}

Cpu caller(unsigned address, unsigned ret) {
    Cpu cpu{};
    cpu.budget = 10'000'000;
    set32(cpu.r[4], descriptor);
    set32(cpu.r[5], address);
    set32(cpu.r[29], stack);
    set32(cpu.r[31], ret);
    for (unsigned i = 0; i < 16; ++i) st32(vars + i * 4, i);
    return cpu;
}

std::array<std::uint32_t, 50> read_labels() {
    std::array<std::uint32_t, 50> result;
    for (unsigned i = 0; i < result.size(); ++i) result[i] = ld32(labels + i * 4);
    return result;
}

unsigned compare_event(const std::filesystem::path &directory, unsigned id) {
    active_id = id;
    payload = read(directory / (std::to_string(id) + ".evd"));
    Cpu load_cpu{};
    set32(load_cpu.r[4], id);
    set32(load_cpu.r[16], raw);
    set32(load_cpu.r[18], descriptor);
    set32(load_cpu.r[29], stack);
    st32(descriptor + 4, records);
    const auto reads_before = installed_reads;
    at1_event::size(load_cpu);
    check(load_cpu.r[2].d[0] == payload.size(), "event size differs from installed payload");
    check(at1_event::load(load_cpu) && installed_reads == reads_before + 1,
          "event activation must consume the resource already prepared for its size");

    const auto address = ld32(descriptor + 8);
    const std::vector<std::uint8_t> loaded(g_ram + raw, g_ram + raw + payload.size());
    st16(descriptor + 1440, id);
    auto old = caller(address, campaign_link);
    retail_link_labels(old);
    const auto expected = read_labels();
    fill_ram(labels, 0xab, 50 * 4);
    auto native = caller(address, campaign_link);
    native_link_labels(native);
    check(expected == linked_labels.entries && linked_labels.words == old.r[2].d[0] &&
          read_labels()[0] == 0xababababu && read_labels()[49] == 0xababababu &&
          old.r[2].d[0] == native.r[2].d[0] &&
          native.pc == campaign_link && native.budget == old.budget,
          "campaign labels, length, or virtual time differ from the original");

    old = caller(address, substitute_return);
    retail_substitute_variables(old);
    const std::vector<std::uint8_t> original(g_ram + raw, g_ram + raw + payload.size());
    copy_to_ram(raw, loaded.data(), loaded.size());
    st32(stack + 16, campaign_start);
    native = caller(address, substitute_return);
    native_substitute_variables(native);
    check(std::equal(original.begin(), original.end(), g_ram + raw) &&
          native.pc == substitute_return && native.budget == old.budget,
          "campaign operand publication or virtual time differs from the original");
    check(installed_reads == reads_before + 1, "activation reopened the event resource");
    return std::any_of(expected.begin(), expected.end(), [](auto label) { return label != 0xffffffffu; });
}

void embedded_program() {
    constexpr auto label = at1::event::label_opcode;
    constexpr auto end = at1::event::stream_end;
    constexpr auto variable = at1::event::first_variable;
    const std::array words{label, 4u, label, 4u, end};
    copy_to_ram(raw, words.data(), sizeof(words));
    st32(raw - 4, 0xffffffffu);  // Embedded commands have no EVD extent prefix.
    st32(descriptor + 8, raw);
    auto original = caller(raw, 0x195b10);
    retail_link_labels(original);
    const auto expected = read_labels();
    fill_ram(labels, 0xab, 50 * 4);
    auto native = caller(raw, 0x195b10);
    native_link_labels(native);
    check(expected == linked_labels.entries && linked_labels.entries[4] == 2 &&
          read_labels()[4] == 0xababababu && native.r[2].d[0] == words.size() &&
          native.pc == original.pc && native.budget == original.budget,
          "duplicate embedded labels must target the later definition");

    native = caller(raw, 0x195b10);
    native.budget = 20;
    native_link_labels(native);
    check(scheduler_calls == 1 && native.pc == (0x195b10 | kUnwind) && expected == linked_labels.entries,
          "a due scheduler event must see a complete label table and resume at the caller");

    const std::array operands{variable, variable + 15, 0xffffffffu, end};
    copy_to_ram(raw, operands.data(), sizeof(operands));
    original = caller(raw, substitute_return);
    st32(vars, end);
    retail_substitute_variables(original);
    const std::array rewritten{ld32(raw), ld32(raw + 4), ld32(raw + 8), ld32(raw + 12)};
    copy_to_ram(raw, operands.data(), sizeof(operands));
    native = caller(raw, substitute_return);
    st32(vars, end);
    st32(stack + 16, 0x195b34);
    native_substitute_variables(native);
    check((rewritten == std::array{end, 15u, 0xffffffffu, end}) && native.budget == original.budget &&
          std::memcmp(rewritten.data(), g_ram + raw, sizeof(rewritten)) == 0,
          "embedded variable slots, substituted terminator, or virtual time drifted");

    st32(raw, label);
    st32(raw + 4, 50);
    st32(raw + 8, end);
    native = caller(raw, 0x195b10);
    try { native_link_labels(native); }
    catch (const std::runtime_error &) {
        check(expected == linked_labels.entries, "invalid embedded input partially changed label targets");
        return;
    }
    throw std::runtime_error("out-of-range label accepted");
}
}

int main(int argc, char **argv) try {
    check(argc == 3, "expected original boot ELF and installed Event directory");
    const auto elf = read(argv[1]);
    check(elf.size() == 9974324, "retail boot ELF extent");
    std::memcpy(ps2::g_ram + 0x100000, elf.data() + 0x1000, 9938616);
    unsigned linked = 0;
    for (unsigned id = 0; id < 976; ++id) linked += compare_event(argv[2], id);
    check(linked == 152 && installed_reads == 976, "incomplete retail roster");
    embedded_program();
    std::cout << "976 retail EVD activations, 152 with label targets, plus embedded and scheduler cases\n";
    return 0;
} catch (const std::exception &error) {
    std::cerr << "Event/" << active_id << ".evd: " << error.what() << '\n';
    return 1;
}
