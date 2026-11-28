// Differential oracle is the unchanged actual AOT function, emitted by the
// Python runner. Full Cpu bytes and every widget byte are compared, including
// the original instruction budget and upper register lanes. No game/GPU claim.
#include "ps2/cpu.hpp"
#include "ps2/memory.hpp"
#include "ps2/mmi.hpp"
#include "at1_system_menu.hpp"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace ps2 {
std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
bool g_watch_on = false;
std::uint32_t g_watch_base{}, g_watch_end{};
bool allow_preemption = false;
unsigned preemptions = 0;
void watch_hit(std::uint32_t, std::uint32_t, const char *) { throw std::runtime_error("watch bypass"); }
bool preempt(Cpu &) {
    if (!allow_preemption) throw std::runtime_error("unexpected reference preemption");
    ++preemptions;
    return true;
}
void breakpoint(Cpu &, std::uint32_t) { throw std::runtime_error("unexpected reference breakpoint"); }
std::uint8_t slow_ld8(std::uint32_t) { throw std::runtime_error("MMIO ld8"); }
std::uint16_t slow_ld16(std::uint32_t) { throw std::runtime_error("MMIO ld16"); }
std::uint32_t slow_ld32(std::uint32_t) { throw std::runtime_error("MMIO ld32"); }
void slow_st8(std::uint32_t, std::uint8_t) { throw std::runtime_error("MMIO st8"); }
void slow_st64(std::uint32_t, std::uint64_t) { throw std::runtime_error("MMIO st64"); }
void slow_st16(std::uint32_t, std::uint16_t) { throw std::runtime_error("MMIO st16"); }
void slow_st32(std::uint32_t, std::uint32_t) { throw std::runtime_error("MMIO st32"); }
}

#include "system_menu_actual_aot.hpp"

namespace {
using namespace ps2;
void check(bool ok, const char *why) { if (!ok) throw std::runtime_error(why); }
constexpr std::uint32_t owner = 0x1800000;
std::vector<std::uint8_t> original_widgets;
Cpu initial{};
std::uint64_t cases = 0;
std::uint64_t refusals = 0;
std::uint64_t minimum_budget_cases = 0;
std::uint64_t preemption_and_resume_cases = 0;
std::uint64_t unselected_cases = 0;

Cpu fresh() {
    Cpu c = initial;
    c.pc = at1_system_menu_binding.entry;
    c.budget = 10000;
    c.r[4].sd[0] = owner;
    c.r[28].sd[0] = at1_system_menu_binding.global_pointer;
    c.r[29].sd[0] = owner - at1_system_menu_binding.caller_stack_bytes;
    c.r[31].sd[0] = at1_system_menu_binding.continuation;
    return c;
}
void restore() {
    std::memcpy(g_ram + at1_system_menu_binding.widgets - 32,
                original_widgets.data(), original_widgets.size());
}
void compare(int selected, int choices, int first, int second, int mode, int budget = 10000) {
    const auto &b = at1_system_menu_binding;
    st16(owner + b.selected_offset, std::uint16_t(selected));
    for (int i = 0; i < 3; ++i) g_ram[b.settings + i] = (choices >> i) & 1;
    g_ram[b.settings + 4] = std::uint8_t(first);
    g_ram[b.settings + 3] = std::uint8_t(second);
    g_ram[b.settings + 5] = std::uint8_t(mode);
    restore();
    auto expected = fresh();
    expected.budget = budget;
    actual_system_widgets(expected);
    std::array<std::uint8_t, 6> expected_settings;
    std::copy_n(g_ram + b.settings, expected_settings.size(), expected_settings.begin());
    std::vector<std::uint8_t> pixels(original_widgets.size());
    std::memcpy(pixels.data(), g_ram + b.widgets - 32, pixels.size());
    restore();
    auto actual = fresh();
    actual.budget = budget;
    check(at1_system_menu::prepare(actual, b), "native declined admitted original state");
    if (std::memcmp(&expected, &actual, sizeof actual) != 0) {
        for (unsigned i = 0; i < 32; ++i)
            if (std::memcmp(&expected.r[i], &actual.r[i], sizeof(Reg128)))
                std::cerr << "register " << i << " expected=" << expected.r[i].d[0]
                          << " actual=" << actual.r[i].d[0] << '\n';
        std::cerr << "budget expected=" << expected.budget << " actual=" << actual.budget << '\n';
        throw std::runtime_error("full CPU differential mismatch");
    }
    check(std::equal(pixels.begin(), pixels.end(), g_ram + b.widgets - 32), "widget/guard byte mismatch");
    check(std::equal(expected_settings.begin(), expected_settings.end(), g_ram + b.settings), "source settings changed");
    if (budget == int(b.instruction_budget) - (selected >= 6 ? 1 : 0)) {
        check(actual.budget == 0, "minimum budget did not finish exactly at boundary");
        ++minimum_budget_cases;
    }
    if (selected >= 6) ++unselected_cases;
    ++cases;
}

void refusal(Cpu c, const char *name) {
    const auto &b = at1_system_menu_binding;
    const auto before = c;
    const std::vector<std::uint8_t> all_before(g_ram, g_ram + kRamSize);
    check(!at1_system_menu::prepare(c, b), name);
    check(!std::memcmp(&before, &c, sizeof c), "refusal mutated CPU");
    check(std::equal(all_before.begin(), all_before.end(), g_ram), "refusal mutated RAM");
    ++refusals;
}

void preemption_and_resume(int budget) {
    const auto &b = at1_system_menu_binding;
    restore();
    auto expected = fresh();
    expected.budget = budget;
    allow_preemption = true;
    preemptions = 0;
    actual_system_widgets(expected);
    check(preemptions == 1, "reference did not yield at the original loop boundary");
    check(expected.pc == (0x002cd898u | kUnwind), "reference yielded outside its loop");
    std::vector<std::uint8_t> yielded(original_widgets.size());
    std::memcpy(yielded.data(), g_ram + b.widgets - 32, yielded.size());
    restore();
    auto actual = fresh();
    actual.budget = budget;
    preemptions = 0;
    hooked_system_widgets(actual);
    check(preemptions == 1, "hook bypassed the original scheduling boundary");
    check(!std::memcmp(&expected, &actual, sizeof actual), "yielded CPU differential mismatch");
    check(std::equal(yielded.begin(), yielded.end(), g_ram + b.widgets - 32),
          "yielded widget differential mismatch");

    // The runtime resumes the original loop label, where no native hook is
    // inserted. Continue both actual bodies from precisely their yielded state.
    allow_preemption = false;
    expected.budget = actual.budget = 10000;
    actual_system_widgets(expected);
    std::vector<std::uint8_t> finished(original_widgets.size());
    std::memcpy(finished.data(), g_ram + b.widgets - 32, finished.size());
    std::memcpy(g_ram + b.widgets - 32, yielded.data(), yielded.size());
    hooked_system_widgets(actual);
    check(!std::memcmp(&expected, &actual, sizeof actual), "resumed CPU differential mismatch");
    check(std::equal(finished.begin(), finished.end(), g_ram + b.widgets - 32),
          "resumed widget differential mismatch");
    check(actual.pc == b.continuation, "resumed function did not return to original caller");
    ++preemption_and_resume_cases;
}
}

int main(int argc, char **argv) {
    try {
        check(argc == 2, "expected ELF");
        std::ifstream stream(argv[1], std::ios::binary);
        const std::vector<std::uint8_t> elf{std::istreambuf_iterator<char>(stream), {}};
        check(elf.size() > 52, "ELF input");
        auto word = [&](std::size_t at) { std::uint32_t result; std::memcpy(&result, elf.data()+at, 4); return result; };
        const auto ph = word(28);
        for (unsigned i = 0; i < elf[44] + 256u * elf[45]; ++i) {
            const auto header = ph + 32 * i;
            if (word(header) != 1) continue;
            const auto off = word(header + 4), address = word(header + 8), size = word(header + 16);
            check(address + size <= kRamSize && off + size <= elf.size(), "ELF load span");
            std::memcpy(g_ram + address, elf.data() + off, size);
        }
        const auto &b = at1_system_menu_binding;
        st32(owner, b.widgets);
        // Nonzero lanes and unrelated state make accidental register clearing
        // observable; use only integral Cpu storage and fixed reproducible bytes.
        for (std::size_t i = 0; i < sizeof initial; ++i)
            reinterpret_cast<unsigned char *>(&initial)[i] = static_cast<unsigned char>(i * 73u + 19u);
        original_widgets.assign(g_ram + b.widgets - 32, g_ram + b.widgets + b.widget_bytes + 32);
        const std::vector<std::uint8_t> initial_ram(g_ram, g_ram + kRamSize);
        for (int selected = 0; selected < 6; ++selected)
            for (int choices = 0; choices < 8; ++choices)
                for (int mode = 0; mode < 3; ++mode)
                    for (int first = 0; first <= 100; ++first)
                        for (int second = 0; second <= 100; ++second)
                            compare(selected, choices, first, second, mode);
        // The source compares the selected halfword against each of its six
        // rows; it never uses it as a table index. The native PC seventh entry
        // and signed-halfword boundaries therefore hide all original markers.
        for (int selected : {6, 7, 32767, 32768, 65535})
            for (int choices = 0; choices < 8; ++choices)
                for (int mode = 0; mode < 3; ++mode)
                    for (int first : {0, 37, 100})
                        for (int second : {0, 81, 100})
                            compare(selected, choices, first, second, mode);
        for (int selected : {6, 7, 32767, 32768, 65535})
            compare(selected, 7, 100, 99, 2, int(b.instruction_budget) - 1);
        // Both u16 knob coordinates wrap exactly as original stores do.
        for (auto origin : {0u, 4u, 5u, 32767u, 65535u}) {
            for (const auto &meter : b.layout.meters) {
                const auto value = std::uint16_t(origin);
                std::memcpy(original_widgets.data() + 32 + meter.origin_offset, &value, 2);
            }
            compare(5, 7, 100, 99, 2, int(b.instruction_budget));
        }
        // No byte outside the original widget range, owner selected halfword
        // and test-injected six settings bytes may have changed.
        for (std::uint32_t i = 0; i < kRamSize; ++i) {
            const bool allowed = (i >= b.widgets && i < b.widgets + b.widget_bytes) ||
                (i >= b.settings && i < b.settings + 6) ||
                (i >= owner + b.selected_offset && i < owner + b.selected_offset + 2);
            if (!allowed) check(g_ram[i] == initial_ram[i], "write escaped original fields");
        }
        auto c = fresh(); c.budget = int(b.instruction_budget) - 1; refusal(c, "low budget admitted");
        st16(owner + b.selected_offset, 6);
        c = fresh(); c.budget = int(b.instruction_budget) - 2; refusal(c, "no-selection low budget admitted");
        st16(owner + b.selected_offset, 5);
        g_watch_on = true; refusal(fresh(), "memory watch bypassed"); g_watch_on = false;
        c = fresh(); ++c.r[31].d[0]; refusal(c, "unknown caller admitted");
        c = fresh(); ++c.r[28].d[0]; refusal(c, "unknown global pointer admitted");
        c = fresh(); --c.r[29].d[0]; refusal(c, "wrong owner lifetime admitted");
        c = fresh(); c.r[4].d[0] = kRamSize - 16; refusal(c, "owner overflow admitted");
        st16(owner + b.selected_offset, 5);
        for (auto value : {101u, 128u, 255u}) {
            g_ram[b.settings + 4] = value; refusal(fresh(), "out-of-range volume admitted");
        }
        g_ram[b.settings + 4] = 50;
        g_ram[b.settings] = 2; refusal(fresh(), "out-of-range choice admitted"); g_ram[b.settings] = 1;
        g_ram[b.settings + 5] = 3; refusal(fresh(), "out-of-range mode admitted"); g_ram[b.settings + 5] = 2;
        const auto selected_table = ld32(b.selection_table);
        st32(b.selection_table, 999); refusal(fresh(), "changed highlight table admitted");
        st32(b.selection_table, selected_table);
        const auto label = ld32(b.choice_tables[0]);
        st32(b.choice_tables[0], 0); refusal(fresh(), "changed original label pointer admitted");
        st32(b.choice_tables[0], label);
        st32(owner, b.widgets + 48); refusal(fresh(), "unknown widget owner admitted"); st32(owner, b.widgets);
        for (int budget : {0, 32, 64}) preemption_and_resume(budget);

        // Comparable component timing, not a game FPS or GPU measurement.
        std::vector<double> reference_times, native_times;
        std::uint64_t checksum = 0;
        for (int batch = 0; batch < 9; ++batch) {
            for (bool native : {bool(batch & 1), !bool(batch & 1)}) {
                const auto start = std::chrono::steady_clock::now();
                for (int i = 0; i < 100000; ++i) {
                    auto run = fresh();
                    if (native) check(at1_system_menu::prepare(run, b), "benchmark declined");
                    else actual_system_widgets(run);
                    checksum += run.pc + run.budget + ld16(b.widgets + b.layout.modes[0]);
                }
                const auto ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / 100000;
                (native ? native_times : reference_times).push_back(ns);
            }
        }
        auto sorted_reference = reference_times, sorted_native = native_times;
        std::sort(sorted_reference.begin(), sorted_reference.end());
        std::sort(sorted_native.begin(), sorted_native.end());
        std::cout << "{\"cases\":" << cases << ",\"full_cpu_and_widgets_equal\":true,\"refusal_checks\":" << refusals << ','
                  << "\"minimum_budget_cases\":" << minimum_budget_cases << ",\"minimum_selected_budget\":" << b.instruction_budget << ','
                  << "\"minimum_unselected_budget\":" << b.instruction_budget-1 << ','
                  << "\"unselected_cases\":" << unselected_cases << ','
                  << "\"preemption_and_resume_cases\":" << preemption_and_resume_cases << ','
                  << "\"game_launched\":false,\"component_median_ns\":{\"aot\":" << sorted_reference[4]
                  << ",\"native\":" << sorted_native[4] << "},\"component_samples_ns\":{\"aot\":[";
        for (std::size_t i = 0; i < reference_times.size(); ++i) std::cout << (i ? "," : "") << reference_times[i];
        std::cout << "],\"native\":[";
        for (std::size_t i = 0; i < native_times.size(); ++i) std::cout << (i ? "," : "") << native_times[i];
        std::cout << " ]},\"timing_batches\":9,\"calls_per_batch\":100000,"
                  << "\"timing_order\":\"alternating AOT-first/native-first, first batch AOT-first\","
                  << "\"checksum\":" << checksum << "}\n";
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n'; return 1;
    }
}
