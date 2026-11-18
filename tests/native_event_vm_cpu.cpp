#include "at1/event.hpp"
#include "at1_event_vm.hpp"
#include "ps2/disc.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <tuple>
#include <vector>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{};
alignas(16) std::uint8_t g_spr[kScratchpadSize]{};
bool g_watch_on = false;
std::uint32_t g_watch_base = 0, g_watch_end = 0;
void watch_hit(std::uint32_t, std::uint32_t, const char *) { throw std::runtime_error("watch"); }
std::uint32_t slow_ld32(std::uint32_t) { throw std::runtime_error("unexpected event MMIO read"); }
void slow_st8(std::uint32_t, std::uint8_t) { throw std::runtime_error("unexpected event MMIO byte write"); }
void slow_st16(std::uint32_t, std::uint16_t) { throw std::runtime_error("unexpected event MMIO halfword write"); }
void slow_st32(std::uint32_t, std::uint32_t) { throw std::runtime_error("unexpected event MMIO write"); }
bool preempt(Cpu &) { throw std::runtime_error("unexpected event preemption"); }
std::uint32_t disc::named_resource(std::string_view, std::size_t, std::vector<std::uint8_t> *) {
    throw std::runtime_error("unexpected named resource read in Event VM");
}
}

namespace {
using namespace ps2;
namespace vm = ps2::at1_event_vm;
constexpr auto raw = 0x1001000u, descriptor = 0x1201000u, descriptor_size = 23344u;
constexpr auto label_offset = 1184u, slots = 23276u, end = 0x7ffff03fu;
constexpr auto first_variable = 0x7ffffff0u, label = 0x7ffff057u;
unsigned substitutions = 0, links = 0, instrumented_hits = 0;
unsigned event_variables = 0, event_labels = 0, rejected_substitutions = 0, rejected_links = 0;

bool instrumented_substitute_variables(Cpu &c) {
    const bool result = vm::substitute_variables(c);
    instrumented_hits += result;
    return result;
}
bool instrumented_link_labels(Cpu &c) {
    const bool result = vm::link_labels(c);
    instrumented_hits += result;
    return result;
}

#include "at1_event_vm_aot.inc"

void check(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}
auto read(const std::filesystem::path &path) {
    std::ifstream input(path, std::ios::binary);
    check(bool(input), "missing installed fixture input");
    return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(input), {});
}
bool same_cpu(const Cpu &a, const Cpu &b) {
    const auto scalar = [](const Cpu &c) {
        const auto &v = c.vu0;
        return std::tie(c.sa, c.pc, c.budget, c.base, c.facc, c.fcr31, c.pcr_at,
                        v.q, v.p, v.i, v.r, v.mac, v.status, v.clip, v.cmsar0, v.tpc);
    };
    const auto equal = [](const auto &x, const auto &y) { return std::memcmp(&x, &y, sizeof(x)) == 0; };
    return scalar(a) == scalar(b) && equal(a.r,b.r) && equal(a.hi,b.hi) && equal(a.lo,b.lo) &&
           equal(a.f,b.f) && equal(a.cop0,b.cop0) && equal(a.pcr,b.pcr) &&
           equal(a.vu0.vf,b.vu0.vf) && equal(a.vu0.acc,b.vu0.acc) && equal(a.vu0.vi,b.vu0.vi);
}

Cpu setup(std::span<const std::uint8_t> bytes, unsigned offset) {
    std::memcpy(g_ram + raw, bytes.data(), bytes.size());
    std::memset(g_ram + descriptor, 0xa5, descriptor_size);
    st32(descriptor + 8, raw + offset);
    for (unsigned i = 0; i < 16; ++i)
        st32(descriptor + slots + i * 4, i);
    Cpu cpu{};
    for (unsigned i = 1; i < 32; ++i) {
        cpu.r[i].d[0] = i * 0x12345678u;
        cpu.r[i].d[1] = i * 0x111111111ull;
    }
    cpu.budget = 10'000'000;
    cpu.r[4].d[0] = descriptor;
    cpu.r[5].d[0] = raw + offset;
    cpu.r[31].d[0] = 0x195324u;
    return cpu;
}

bool compare(Cpu before, unsigned raw_size, bool (*native_fn)(Cpu &),
             void (*original_fn)(Cpu &), void (*instrumented_fn)(Cpu &)) {
    const std::vector<std::uint8_t> initial_raw(g_ram + raw, g_ram + raw + raw_size);
    const std::vector<std::uint8_t> initial_desc(g_ram + descriptor, g_ram + descriptor + descriptor_size);
    auto native = before;
    if (!native_fn(native)) {
        check(same_cpu(native, before) &&
              std::equal(initial_raw.begin(), initial_raw.end(), g_ram + raw) &&
              std::equal(initial_desc.begin(), initial_desc.end(), g_ram + descriptor),
              "refused Event VM path changed CPU/RAM");
        return false;
    }

    const std::vector<std::uint8_t> expected_raw(g_ram + raw, g_ram + raw + raw_size);
    const std::vector<std::uint8_t> expected_desc(g_ram + descriptor, g_ram + descriptor + descriptor_size);
    auto verify = [&](void (*fn)(Cpu &)) {
        std::memcpy(g_ram + raw, initial_raw.data(), raw_size);
        std::memcpy(g_ram + descriptor, initial_desc.data(), descriptor_size);
        auto candidate = before;
        fn(candidate);
        check(same_cpu(candidate, native), "Event VM CPU or cycle budget drift");
        check(std::equal(expected_raw.begin(), expected_raw.end(), g_ram + raw),
              "Event VM command stream drift");
        check(std::equal(expected_desc.begin(), expected_desc.end(), g_ram + descriptor),
              "Event VM descriptor or label table drift");
    };
    verify(original_fn);
    const auto hits = instrumented_hits;
    verify(instrumented_fn);
    check(instrumented_hits == hits + 1, "generated Event VM hook missed native implementation");
    return true;
}

void compare_event(const std::filesystem::path &directory, unsigned id) {
    const auto path = directory / (std::to_string(id) + ".evd");
    const auto bytes = read(path);
    const auto source = at1::event::parse(bytes);
    auto cpu = setup(bytes, source.streams[0]);
    const bool substituted = compare(cpu, bytes.size(), vm::substitute_variables,
                                     retail_substitute_variables, native_substitute_variables);
    if (substituted) {
        ++substitutions;
        if (!std::equal(bytes.begin(), bytes.end(), g_ram + raw)) ++event_variables;
    } else {
        ++rejected_substitutions;
    }
    if (compare(cpu, bytes.size(), vm::link_labels, retail_link_labels, native_link_labels)) {
        ++links;
        for (unsigned i = 0; i < 50; ++i) {
            if (ld32(descriptor + label_offset + i * 4) != 0xffffffffu) {
                ++event_labels;
                break;
            }
        }
    } else {
        ++rejected_links;
    }
}

void edge_cases() {
    const std::array words{5u, label, 4u, label, 4u, end};
    const auto as_bytes = std::span(reinterpret_cast<const std::uint8_t *>(words.data()), sizeof(words));
    auto cpu = setup(as_bytes, 4);
    check(compare(cpu, as_bytes.size(), vm::link_labels, retail_link_labels, native_link_labels),
          "duplicate labels supported");
    check(ld32(descriptor + label_offset + 4 * 4) == 2, "later labels replace earlier definitions");
    cpu = setup(as_bytes, 4);
    cpu.budget = 412;
    check(!compare(cpu, as_bytes.size(), vm::link_labels, retail_link_labels, native_link_labels),
          "one missing label-link cycle must preserve CPU/RAM");
    cpu.budget = 413;
    check(compare(cpu, as_bytes.size(), vm::link_labels, retail_link_labels, native_link_labels),
          "exact label-link budget");
    const std::array empty_stream{1u, end};
    const auto empty_bytes = std::span(reinterpret_cast<const std::uint8_t *>(empty_stream.data()), sizeof(empty_stream));
    cpu = setup(empty_bytes, 4);
    cpu.budget = 363;
    check(compare(cpu, empty_bytes.size(), vm::link_labels, retail_link_labels, native_link_labels),
          "empty instruction stream uses its exact retail budget and registers");

    cpu = setup(as_bytes, 4);
    cpu.r[5].d[0] |= 1ull << 32;
    check(!compare(cpu, as_bytes.size(), vm::link_labels, retail_link_labels, native_link_labels),
          "noncanonical stream high bits must not be truncated");
    cpu = setup(as_bytes, 4);
    cpu.r[4].d[0] |= 1ull << 32;
    check(!compare(cpu, as_bytes.size(), vm::link_labels, retail_link_labels, native_link_labels),
          "noncanonical descriptor high bits must not be truncated");

    cpu = setup(as_bytes, 4);
    constexpr auto widths = 0x73abb0u;
    cpu.r[4].d[0] = widths - label_offset;
    st32(cpu.r[4].w[0] + 8, raw + 4);
    const auto width_bytes = at1::event::opcode_width_entries * 4;
    const std::vector<std::uint8_t> original_widths(g_ram + widths, g_ram + widths + width_bytes);
    check(!compare(cpu, as_bytes.size(), vm::link_labels, retail_link_labels, native_link_labels) &&
          std::equal(original_widths.begin(), original_widths.end(), g_ram + widths),
          "label output overlapping opcode widths must preserve the original table");

    cpu = setup(as_bytes, 4);
    cpu.r[4].d[0] = raw - label_offset;
    st32(cpu.r[4].w[0] + 8, raw + 4);
    check(!compare(cpu, as_bytes.size(), vm::link_labels, retail_link_labels, native_link_labels),
          "label output overlapping the input stream must preserve the program");

    cpu = setup(as_bytes, 4);
    g_watch_on = true;
    const bool watched = compare(cpu, as_bytes.size(), vm::link_labels, retail_link_labels, native_link_labels);
    g_watch_on = false;
    check(!watched, "watchpoint must keep the guest routine authoritative");

    const std::array bad_label{3u, label, 50u, end};
    const auto bad_bytes = std::span(reinterpret_cast<const std::uint8_t *>(bad_label.data()), sizeof(bad_label));
    cpu = setup(bad_bytes, 4);
    check(!compare(cpu, bad_bytes.size(), vm::link_labels, retail_link_labels, native_link_labels),
          "out-of-range label ID with complete instruction and terminator");

    std::array<std::uint32_t, 19> vars{};
    vars[0] = vars.size() - 1;
    for (unsigned i = 0; i < 16; ++i) vars[i + 1] = first_variable + i;
    vars[17] = 0xffffffffu;
    vars[18] = end;
    const auto vars_bytes = std::span(reinterpret_cast<const std::uint8_t *>(vars.data()), sizeof(vars));
    cpu = setup(vars_bytes, 4);
    st32(descriptor + slots, end);
    check(compare(cpu, vars_bytes.size(), vm::substitute_variables,
                  retail_substitute_variables, native_substitute_variables), "full variable range");
    check(ld32(raw + 4) == end && ld32(raw + 68) == 0xffffffffu, "terminator substitution and negative literal");
    for (unsigned i = 1; i < 16; ++i)
        check(ld32(raw + 4 + i * 4) == i, "replacement terminator did not end scanning");

    for (auto data : {std::array{2u, label, 50u}, std::array{2u, 0x7ffff1c8u, end},
                      std::array{2u, 0x7ffff000u, end}, std::array{0xffffffffu, label, end}}) {
        auto bytes = std::span(reinterpret_cast<const std::uint8_t *>(data.data()), sizeof(data));
        cpu = setup(bytes, 4);
        check(!compare(cpu, bytes.size(), vm::link_labels, retail_link_labels, native_link_labels),
              "malformed event link refused without write");
    }
    cpu = setup(vars_bytes, 4);
    cpu.budget = 20;
    check(!compare(cpu, vars_bytes.size(), vm::substitute_variables,
                   retail_substitute_variables, native_substitute_variables), "short remaining budget");
}
}

int main(int argc, char **argv) try {
    check(argc == 3, "expected original boot ELF and installed Event directory");
    const auto elf = read(argv[1]);
    check(elf.size() == 9974324, "retail boot ELF extent");
    std::memcpy(ps2::g_ram + 0x100000, elf.data() + 0x1000, 9938616);
    for (unsigned id = 0; id < 976; ++id) {
        try {
            compare_event(argv[2], id);
        } catch (const std::exception &e) {
            throw std::runtime_error("Event/" + std::to_string(id) + ".evd: " + e.what());
        }
    }
    edge_cases();
    std::cout << "976 retail EVDs, " << substitutions << " variable scans, " << links
              << " label links, " << event_variables << " files with variables, "
              << event_labels << " files with linked labels, " << rejected_substitutions << "/"
              << rejected_links << " compatibility fallbacks, " << instrumented_hits
              << " generated native calls" << std::endl;
    check(substitutions == 976 && links == 976 && event_labels == 152,
          "native passes did not cover the retail primary streams");
    return 0;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
