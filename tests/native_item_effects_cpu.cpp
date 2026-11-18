#include "native_item_effects_aot.inc"

using AotEntry = void (*)(Cpu&, unsigned, unsigned);
unsigned cases = 0;
std::vector<std::uint8_t> input(kRamSize), expected(kRamSize);

Cpu entry(unsigned a0, unsigned a1 = 0, unsigned a2 = 0) {
    Cpu cpu{};
    for (unsigned i = 1; i < 32; ++i) {
        cpu.r[i].d[0] = i * 0x1234u;
        cpu.r[i].d[1] = i * 0x111111111u;
    }
    cpu.budget = 1000000;
    set32(cpu.r[4], a0);
    set32(cpu.r[5], a1);
    set32(cpu.r[6], a2);
    set32(cpu.r[29], SP);
    set32(cpu.r[31], 0x765432);
    return cpu;
}

void compare(Cpu before, AotEntry original, AotEntry transformed, const char* effect, unsigned depth = 0) {
    ++cases;
    std::memcpy(input.data(), g_ram, kRamSize);
    Cpu a = before, b = before;
    original(a, 0, depth);
    std::memcpy(expected.data(), g_ram, kRamSize);
    std::memcpy(g_ram, input.data(), kRamSize);
    transformed(b, 0, depth);
    if (std::memcmp(expected.data(), g_ram, kRamSize) != 0) {
        const auto difference = std::mismatch(expected.begin(), expected.end(), g_ram);
        std::cerr << effect << " RAM mismatch " << std::hex << difference.second - g_ram
                  << " expected " << int(*difference.first) << " actual " << int(*difference.second) << '\n';
        throw std::runtime_error("RAM mismatch");
    }
    for (unsigned i = 0; i < 32; ++i) {
        if (std::memcmp(&a.r[i], &b.r[i], sizeof(Reg128)) != 0) {
            std::cerr << effect << " register " << i << " expected " << a.r[i].sd[0]
                      << " actual " << b.r[i].sd[0] << '\n';
            throw std::runtime_error("GPR mismatch");
        }
    }
    if (a.budget != b.budget) {
        std::cerr << effect << " budget expected " << a.budget << " actual " << b.budget << '\n';
        throw std::runtime_error("cycle budget mismatch");
    }
    check(a.pc == b.pc && std::memcmp(&a.hi, &b.hi, sizeof(Reg128)) == 0 &&
          std::memcmp(&a.lo, &b.lo, sizeof(Reg128)) == 0, "PC and HI/LO");
    check(retail::success_sound == native::success_sound && retail::fail_sound == native::fail_sound &&
          retail::animation_requests == native::animation_requests, "source-visible events");
}

int main(int argc, char **argv) try {
    check(argc == 2, "retail ELF argument");
    std::ifstream file(argv[1], std::ios::binary);
    std::vector<char> bytes((std::istreambuf_iterator<char>(file)), {});
    check(bytes.size() == 9974324, "retail ELF bytes");
    std::memcpy(g_ram + 0x100000, bytes.data() + 0x1000, 9938616);

    for (unsigned item : {119u, 120u, 121u, 122u}) {
        for (unsigned members : {1u, 8u}) {
            for (int hp : {0, 50, 990, 1000}) {
                setup(item, hp, members);
                const unsigned target = members - 1;
                st32(T + 54928, target);
                const auto old_hits = vital_hits;
                const auto old_consumed = inventory_hits;
                compare(entry(T), retail::original_327dfc, native::original_327dfc, "single healing");
                check(vital_hits == old_hits + 1 && inventory_hits == old_consumed + (hp < 1000), "single Items activates native code");

                setup(item, hp, members);
                const auto party_hits = vital_hits;
                const auto party_consumed = inventory_hits;
                compare(entry(T), retail::original_32818c, native::original_32818c, "whole-party healing");
                check(vital_hits == party_hits + members && inventory_hits == party_consumed + (hp < 1000), "party Items activates native code");
            }
        }
    }
    check(range_hits == 64, "all retail item ranges handled");

    for (unsigned actor : {0u, 1u, 2u, 7u, 8u, 196u}) {
        for (unsigned stat : {0u, 1u}) {
            const auto address = ACTORS + actor * 228 + stat * 2;
            for (int delta : {-32768, -200, 0, 140, 9980, 32767}) {
                st16(address + 2, 240);
                st16(address + 44, 300);
                const auto old_hits = vital_hits;
                compare(entry(actor, stat, static_cast<unsigned>(delta)),
                        retail::original_184fc4, native::original_184fc4, "direct actor vital");
                check(vital_hits == old_hits + 1, "direct vitality used native code");
            }
        }
    }

    for (unsigned count : {0u, 1u, 4u, 99u, 100u, 127u, 128u, 255u}) {
        for (int delta : {-128, -1, 0}) {
            st8(INVENTORY + 120 * 3, count);
            const auto old_hits = inventory_hits;
            compare(entry(120, static_cast<unsigned>(delta)), retail::original_31aba0,
                    native::original_31aba0, "direct inventory delta");
            check(inventory_hits == old_hits + 1, "inventory adjustment used native code");
        }
    }

    const auto native_before = vital_hits;
    compare(entry(1, 2, 5), retail::original_184fc4, native::original_184fc4, "other stat");
    check(vital_hits == native_before, "other stat retains original behavior");
    g_watch_on = true;
    compare(entry(1, 0, 5), retail::original_184fc4, native::original_184fc4, "watched vitality");
    g_watch_on = false;
    check(vital_hits == native_before, "watch mode retains original writes");
    const auto code = ld32(0x184ff4u);
    st32(0x184ff4u, 0);
    compare(entry(1, 0, 5), retail::original_184fc4, native::original_184fc4, "unrecognized entry");
    st32(0x184ff4u, code);
    check(vital_hits == native_before, "unrecognized code retains original branch");

    Cpu short_budget = entry(1, 0, 5);
    short_budget.budget = 24;
    check(!at1_item_effects::apply_vital_delta(short_budget, 0), "insufficient vitality budget");
    check(!at1_item_effects::healing_range(short_budget), "out-of-range item effect pointer");
    short_budget.r[17].d[0] = 119;
    short_budget.r[19].d[0] = 1;
    check(!at1_item_effects::consume_inventory_delta(short_budget), "acquisition retains original event handling");
    std::cout << cases << " AOT parity cases, " << range_hits << " native ranges, "
              << vital_hits << " native vitality changes, " << inventory_hits
              << " native inventory adjustments\n";
    return 0;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
