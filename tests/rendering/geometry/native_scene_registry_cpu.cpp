#include "at1_scene_registry.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
unsigned polls{};
bool preempt(Cpu &) { ++polls; return true; }
std::uint16_t slow_ld16(unsigned) { throw std::runtime_error("device short read"); }
std::uint32_t slow_ld32(unsigned) { throw std::runtime_error("device word read"); }
std::uint64_t slow_ld64(unsigned) { throw std::runtime_error("device long read"); }
void slow_st32(unsigned, std::uint32_t) { throw std::runtime_error("device word write"); }
void slow_st16(unsigned, std::uint16_t) { throw std::runtime_error("device short write"); }
void slow_st64(unsigned, std::uint64_t) { throw std::runtime_error("device long write"); }
}

namespace fixture {
using namespace ps2;
namespace registry = at1_scene_registry;
constexpr unsigned player = 0xd0af00, second_player = player + 464;
constexpr unsigned base = 0x1a00000, stack = 0x1f00000, ret = 0x3e0000;
constexpr unsigned allocated = base + 4096;
constexpr unsigned table = 0xd11e20, padding = 0x48484848, room = 0x16b0000;
using Membership = std::array<unsigned, registry::slot_count>;

struct Event {
    unsigned pc, subject, argument;
    Membership scene;
    bool operator==(const Event &) const = default;
};
std::vector<Event> callbacks;
bool native{}, mutate_during_tick{};
unsigned pause_pc{};

void check(bool pass, const char *description) {
    if (!pass) throw std::runtime_error(description);
}
unsigned at(unsigned slot) {
    return native ? registry::actor_at(slot) : ld32(table + slot * 4);
}
void set(unsigned slot, unsigned address) {
    if (native) registry::actors.set(slot, address);
    else st32(table + slot * 4, address);
}
Membership membership() {
    Membership members{};
    for (unsigned slot = 0; slot < members.size(); ++slot) members[slot] = at(slot);
    return members;
}

void callback(Cpu &c, unsigned pc) {
    const unsigned actor = c.r[4].w[0], arg = c.r[5].w[0];
    callbacks.push_back({pc, actor, arg, membership()});
    switch (pc) {
    case 0x100388:
        check(actor == 16 && arg == registry::actor_bytes, "NPC allocator argument");
        set32(c.r[2], allocated);
        break;
    case 0x1b2df8:
        set32(c.r[2], actor != player && actor != second_player);
        break;
    case 0x1b427c:
        if (mutate_during_tick && actor == base) {
            set(2, 0);
            set(7, base + 1024);
        }
        break;
    case 0x19bc70: case 0x19bae8: case 0x1003c0: case 0x1b3fdc:
    case 0x125db4: case 0x1b5034: case 0x1b52c0:
        break;
    default:
        throw std::runtime_error("unexpected real actor callback");
    }
    // Introduce a suspension on return from the same real callback. Resuming
    // the outer function must neither replay a callback nor republish a slot.
    c.pc = pc == pause_pc ? ret + 4 : c.r[31].w[0];
}
}

#include "native_scene_registry_aot.inc"

namespace fixture {
struct Result {
    unsigned value, yields;
    std::vector<Event> callbacks;
    Membership scene;
};

Result run(bool use_native, const Membership &initial, unsigned pc,
           std::int64_t arg, int budget, unsigned suspend = 0, bool mutate = false) {
    native = use_native;
    pause_pc = suspend;
    mutate_during_tick = mutate;
    callbacks.clear();
    polls = 0;
    registry::actors.clear();
    for (unsigned slot = 0; slot < initial.size(); ++slot) {
        set(slot, initial[slot]);
        if (native) st32(table + slot * 4, padding);
    }
    st32(table + 4 * registry::slot_count, room);
    Cpu c{};
    c.pc = pc;
    c.budget = budget;
    set32(c.r[29], stack);
    set32(c.r[31], ret);
    c.r[4].sd[0] = arg;
    set32(c.r[5], 13);
    for (unsigned calls = 0; c.pc != ret; ++calls) {
        check(calls < 128, "actor consumer did not complete");
        if (native) native_aot::run(c);
        else original_aot::run(c);
        if (c.pc == ret + 4) c.pc = c.r[31].w[0];
        if (c.pc & kUnwind) {
            c.pc &= ~kUnwind;
            c.budget = 37;
        }
    }
    check(c.r[29].w[0] == stack, "callback or actor frame did not return");
    check(ld32(table + 4 * registry::slot_count) == room, "adjacent Qmap slot overwritten");
    if (native) {
        for (unsigned slot = 0; slot < initial.size(); ++slot) {
            check(ld32(table + slot * 4) == padding, "native actor wrote guest membership");
        }
    }
    return {c.r[2].w[0], polls, callbacks, membership()};
}

Result compare(const Membership &initial, unsigned pc, std::int64_t arg, int budget,
               unsigned suspend = 0, bool mutate = false, bool returns_actor = false) {
    const auto reference = run(false, initial, pc, arg, budget, suspend, mutate);
    const auto current = run(true, initial, pc, arg, budget, suspend, mutate);
    if (reference.yields != current.yields || reference.callbacks != current.callbacks ||
        reference.scene != current.scene || (returns_actor && reference.value != current.value)) {
        throw std::runtime_error("field actor source divergence at decimal PC " + std::to_string(pc));
    }
    return current;
}

unsigned check_queries() {
    unsigned cases = 0;
    for (unsigned pc : {0x1af104u, 0x1af14cu}) {
        const unsigned offset = pc == 0x1af104 ? 8 : 186;
        for (int first = -1; first < int(registry::slot_count); ++first) {
            for (unsigned pattern = 0; pattern < 3; ++pattern) {
                for (int budget : {0, 37, 1000}) {
                    Membership initial{};
                    const auto key = first % 2 ? std::int16_t(-32768) : std::int16_t(32767);
                    for (unsigned slot = 0; slot < initial.size(); ++slot) {
                        if (pattern == 0 || (pattern == 1 && slot % 2) || int(slot) == first) {
                            initial[slot] = base + 512 * slot;
                            const bool match = int(slot) == first || (first >= 0 && int(slot) == first + 1);
                            st16(initial[slot] + offset, match ? key : 0);
                        }
                    }
                    const auto result = compare(initial, pc, key, budget, 0, false, true);
                    check(result.value == (first < 0 ? 0 : base + 512 * first), "first signed ID did not win");
                    ++cases;
                }
            }
        }
    }
    return cases;
}

unsigned check_lifecycle() {
    Membership initial{};
    initial[0] = player;
    initial[1] = base;
    initial[2] = second_player;
    initial[14] = base + 512;
    initial[24] = base; // pointer removal selects the first registration
    check(compare(initial, 0x1aed48, 0, 1).scene == Membership{}, "all actors removed on reset");
    check(compare(initial, 0x1aee1c, second_player, 1).scene[0] == second_player, "replace primary actor");
    check(compare(initial, 0x1aee28, allocated, 1).scene[3] == allocated, "first free actor slot");
    const auto created = compare(initial, 0x1aeedc, 7, 1, 0x1b3fdc, false, true);
    check(created.value == allocated && created.callbacks.size() == 2 &&
          created.callbacks[1].scene[3] == allocated, "actor published before constructor");
    Membership full;
    full.fill(base);
    check(compare(full, 0x1aeedc, 3, 5, 0, false, true).value == 0, "full registry reports no allocation");
    const auto detached = compare(initial, 0x1aee6c, base, 1, 0x19bc70);
    check(detached.callbacks.size() == 2 && detached.scene[1] == 0 && detached.scene[24] == base,
          "detachment never frees or removes a second registration");
    check(compare(initial, 0x1af194, 2, 1, 0x19bae8).callbacks.size() == 3,
          "static player cleanup keeps its storage");
    const auto destroyed = compare(initial, 0x1af194, 14, 1, 0x1003c0);
    check(destroyed.callbacks.size() == 4 && destroyed.callbacks.back().pc == 0x1003c0 &&
          destroyed.callbacks.back().scene[14] == base + 512 && destroyed.scene[14] == 0,
          "heap release precedes membership retirement");
    const auto wiped = compare(initial, 0x1af294, 0, 1, 0x19bae8);
    check(wiped.scene[0] == player &&
          std::count_if(wiped.scene.begin(), wiped.scene.end(), [](unsigned actor) { return actor != 0; }) == 1,
          "scene change retains primary player only");
    check(compare(initial, 0x1af0a8, 1, 1, 0, false, true).value == base, "indexed actor lookup");
    check(run(true, initial, 0x1af0a8, 30, 1).value == 0, "an invalid slot cannot read the adjacent room");

    const auto tick = compare(initial, 0x1af328, 0, 1, 0x1b427c, true);
    check(tick.callbacks.size() == 5 && tick.callbacks[2].subject == base + 1024 &&
          tick.callbacks[2].pc == 0x1b427c, "simulation follows live registration changes");
    const auto sorting = compare(initial, 0x1af3ec, 0, 1, 0x1b52c0);
    const auto draw = compare(initial, 0x1af380, 0, 1, 0x1b5034);
    const auto rebound = compare(initial, 0x1af2c8, 0, 1, 0x125db4);
    check(sorting.callbacks.size() == 5 && draw.callbacks.size() == 4 && rebound.callbacks.size() == 5,
          "render, draw and animation keep their distinct source membership");
    return static_cast<unsigned>(created.callbacks.size() + detached.callbacks.size() +
                                 wiped.callbacks.size() + tick.callbacks.size() + sorting.callbacks.size() +
                                 draw.callbacks.size() + rebound.callbacks.size());
}

void check_registration_restore() {
    registry::actors.clear();
    registry::actors.set(2, base);
    const auto first = registry::actors.registration(2).generation;
    registry::actors.set(2, base);
    const auto registered = registry::actors.registration(2);
    check(registered.generation > first, "reused actor storage cannot retain registration identity");
    registry::actors.set(4, base);
    check(registry::actors.unique_slot(base) == registry::slot_count, "ambiguous renderer identity");
    registry::actors.set(4, 0);
    state::Writer output;
    registry::actors.state(output);
    registry::actors.clear();
    state::Reader input(output.out.data(), output.out.size());
    registry::actors.state(input);
    check(registry::actors.unique_slot(base) == 2 &&
          registry::actors.registration(2).generation == registered.generation, "restore live actor identity");
    bool rejected = false;
    try {
        state::Reader truncated(output.out.data(), output.out.size() - 1);
        registry::actors.state(truncated);
    } catch (const std::runtime_error &) {
        rejected = true;
    }
    check(rejected && registry::actors.unique_slot(base) == 2,
          "bad checkpoint cannot partially replace actor membership");
}
}

int main() {
    try {
        const auto queries = fixture::check_queries();
        const auto callbacks = fixture::check_lifecycle();
        fixture::check_registration_restore();
        std::cout << "{\"queries\":" << queries << ",\"callbacks\":" << callbacks << "}\n";
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
