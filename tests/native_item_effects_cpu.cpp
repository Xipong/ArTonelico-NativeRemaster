#include "native_item_effects_aot.inc"

using AotEntry = void (*)(Cpu&, unsigned, unsigned);
unsigned cases = 0;
unsigned refusals = 0;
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

template<class Owner>
void refuses_unchanged(Cpu cpu, Owner owner, const char* reason) {
    ++refusals;
    const auto before = cpu;
    std::memcpy(input.data(), g_ram, kRamSize);
    check(!owner(cpu), reason);
    check(std::memcmp(&before, &cpu, sizeof(Cpu)) == 0, "refusal changed CPU");
    check(std::memcmp(input.data(), g_ram, kRamSize) == 0, "refusal changed RAM");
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

    unsigned bounded_vital_cases = 0, bounded_vital_hits = 0;
    unsigned bounded_inventory_cases = 0, bounded_inventory_hits = 0;
    for (unsigned actor : {0u, 1u, 2u, 7u, 8u, 196u}) {
        for (unsigned stat : {0u, 1u}) {
            const auto address = ACTORS + actor * 228 + stat * 2;
            for (int delta : {-32768, -200, 0, 140, 9980, 32767}) {
                for (int budget : {1000000, -512, -1, 0, 65, 66, 100, 160}) {
                    st16(address + 2, 240);
                    st16(address + 44, 300);
                    const auto old_hits = vital_hits;
                    auto cpu = entry(actor, stat, static_cast<unsigned>(delta));
                    cpu.budget = budget;
                    compare(cpu, retail::original_184fc4, native::original_184fc4, "direct actor vital");
                    if (budget == 1000000) {
                        check(vital_hits == old_hits + 1, "direct vitality used native code");
                    } else {
                        ++bounded_vital_cases;
                        bounded_vital_hits += vital_hits - old_hits;
                    }
                }
            }
        }
    }

    for (unsigned count : {0u, 1u, 4u, 99u, 100u, 127u, 128u, 255u}) {
        for (int delta : {-128, -1, 0}) {
            for (int budget : {1000000, -512, -1, 0, 23, 24, 29, 32, 64, 96}) {
                // Item 0 reaches the hook through the first lookup category;
                // later categories can yield before this owner is entered.
                const unsigned item = budget == 1000000 ? 120 : 0;
                st8(INVENTORY + item * 3, count);
                const auto old_hits = inventory_hits;
                auto cpu = entry(item, static_cast<unsigned>(delta));
                cpu.budget = budget;
                compare(cpu, retail::original_31aba0, native::original_31aba0, "direct inventory delta");
                if (budget == 1000000) {
                    check(inventory_hits == old_hits + 1, "inventory adjustment used native code");
                } else {
                    ++bounded_inventory_cases;
                    bounded_inventory_hits += inventory_hits - old_hits;
                }
            }
        }
    }

    // The getters do not yield for budget exhaustion, but reaching their AOT
    // call-depth limit still returns an unfinished continuation to dispatch.
    for (unsigned actor : {0u, 8u}) {
        for (unsigned stat : {0u, 1u}) {
            for (unsigned depth : {kMaxDepth - 2, kMaxDepth - 1, kMaxDepth}) {
                auto cpu = entry(actor, stat, 5);
                cpu.budget = -1;
                const auto old_hits = vital_hits;
                compare(cpu, retail::original_184fc4, native::original_184fc4, "vital depth limit", depth);
                if (depth < kMaxDepth - 1) {
                    ++bounded_vital_cases;
                    bounded_vital_hits += vital_hits - old_hits;
                } else {
                    check(vital_hits == old_hits, "depth limit preserves original continuation");
                }
            }
        }
    }

    for (unsigned stack : {at1_item_effects::detail::stack_floor + 80, kRamSize}) {
        auto cpu = entry(1, 1, 5);
        cpu.budget = 0;
        set32(cpu.r[29], stack);
        const auto old_hits = vital_hits;
        compare(cpu, retail::original_184fc4, native::original_184fc4, "vital stack bounds");
        ++bounded_vital_cases;
        bounded_vital_hits += vital_hits - old_hits;
    }
    for (unsigned stack : {at1_item_effects::detail::stack_floor + 48, kRamSize}) {
        auto cpu = entry(0, static_cast<unsigned>(-1));
        cpu.budget = 0;
        set32(cpu.r[29], stack);
        const auto old_hits = inventory_hits;
        compare(cpu, retail::original_31aba0, native::original_31aba0, "inventory stack bounds");
        ++bounded_inventory_cases;
        bounded_inventory_hits += inventory_hits - old_hits;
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

    // Start from valid hook frames with exhausted budgets so each real refusal
    // is tested independently of the removed budget admission checks.
    Cpu vital = entry(1, 0, 5);
    vital.budget = 0;
    vital.r[2].d[0] = ACTORS + 228;
    vital.r[16].d[0] = 5;
    vital.r[17].d[0] = 0;
    vital.r[18].d[0] = 1;
    set32(vital.r[29], SP - 64);
    const auto apply = [](Cpu& cpu) { return at1_item_effects::apply_vital_delta(cpu, 0); };
    for (unsigned stack : {at1_item_effects::detail::stack_floor + 8, kRamSize - 56, SP - 63}) {
        auto cpu = vital;
        set32(cpu.r[29], stack);
        refuses_unchanged(cpu, apply, "vital frame bounds");
    }
    auto invalid = vital;
    invalid.r[18].d[0] = 197;
    invalid.r[2].d[0] = ACTORS + 197 * 228;
    refuses_unchanged(invalid, apply, "unrecognized actor");
    invalid = vital;
    invalid.r[17].d[0] = 2;
    refuses_unchanged(invalid, apply, "non-vital stat");
    invalid = vital;
    invalid.r[2].d[0] += 228;
    refuses_unchanged(invalid, apply, "actor lookup mismatch");
    for (unsigned address : {0x184ff4u, 0x184e40u, 0x18496cu, 0x1849d4u}) {
        const auto original = ld32(address);
        st32(address, 0);
        refuses_unchanged(vital, apply, "vital code identity");
        st32(address, original);
    }

    Cpu inventory = entry(120, static_cast<unsigned>(-1));
    inventory.budget = 0;
    inventory.r[17].d[0] = 120;
    inventory.r[19].sd[0] = -1;
    set32(inventory.r[29], SP - 48);
    const auto consume = at1_item_effects::consume_inventory_delta;
    for (unsigned stack : {at1_item_effects::detail::stack_floor - 8, kRamSize - 40, SP - 47}) {
        auto cpu = inventory;
        set32(cpu.r[29], stack);
        refuses_unchanged(cpu, consume, "inventory frame bounds");
    }
    invalid = inventory;
    invalid.r[17].d[0] = at1_item_effects::detail::item_count;
    refuses_unchanged(invalid, consume, "unrecognized item");
    invalid = inventory;
    invalid.r[19].d[0] = 1;
    refuses_unchanged(invalid, consume, "acquisition retains original event handling");
    const auto inventory_code = ld32(0x31abe0u);
    st32(0x31abe0u, 0);
    refuses_unchanged(inventory, consume, "inventory code identity");
    st32(0x31abe0u, inventory_code);
    g_watch_on = true;
    refuses_unchanged(vital, apply, "watched vital preserves intermediate writes");
    refuses_unchanged(inventory, consume, "watched inventory preserves intermediate writes");
    g_watch_on = false;
    refuses_unchanged(entry(1, 0, 5), at1_item_effects::healing_range, "out-of-range item effect pointer");

    std::cout << "Bounded-budget native hits: vitality " << bounded_vital_hits << '/' << bounded_vital_cases
              << ", inventory " << bounded_inventory_hits << '/' << bounded_inventory_cases << '\n';
    check(bounded_vital_hits == bounded_vital_cases && bounded_inventory_hits == bounded_inventory_cases,
          "bounded owners must remain native at low and negative budgets");
    std::cout << cases << " AOT parity cases, " << range_hits << " native ranges, "
              << vital_hits << " native vitality changes, " << inventory_hits
              << " native inventory adjustments, " << refusals << " unchanged refusals\n";
    return 0;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
