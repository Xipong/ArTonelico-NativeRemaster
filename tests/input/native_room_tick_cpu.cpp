#include "at1_room_objects_source.hpp"

#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
bool preempt(Cpu& c) { c.budget = 500; return true; }
std::uint8_t slow_ld8(unsigned) { throw std::runtime_error("device byte read"); }
std::uint16_t slow_ld16(unsigned) { throw std::runtime_error("device short read"); }
std::uint32_t slow_ld32(unsigned) { throw std::runtime_error("device word read"); }
std::uint64_t slow_ld64(unsigned) { throw std::runtime_error("device long read"); }
void slow_ld128(unsigned, Reg128&) { throw std::runtime_error("device vector read"); }
void slow_st8(unsigned, std::uint8_t) { throw std::runtime_error("device byte write"); }
void slow_st16(unsigned, std::uint16_t) { throw std::runtime_error("device short write"); }
void slow_st32(unsigned, std::uint32_t) { throw std::runtime_error("device word write"); }
void slow_st64(unsigned, std::uint64_t) { throw std::runtime_error("device long write"); }
void slow_st128(unsigned, const Reg128&) { throw std::runtime_error("device vector write"); }
void breakpoint(Cpu&, unsigned) { throw std::runtime_error("source math breakpoint"); }
}

namespace fixture {
using namespace ps2;
namespace tick = at1_room_tick_source;
using ::at1::field::ActiveRoomObjects;
constexpr std::uint32_t table = 0xd13e98, ret = 0x100000, stack = 0x1f00000, base = 0x15a0000;
constexpr std::uint32_t motion = base + 1024, mode2 = base + 2048, mode4 = base + 3072;
constexpr std::uint32_t first = base + 4096, last = base + 5120, stationary = base + 6144;
constexpr std::uint32_t attached = base + 7168, model_a = base + 8192, model_b = base + 9216;
constexpr unsigned enabled = 0x100, animated = 2 << 18, readiness = 4 << 18;

struct Event {
    unsigned tick{}, stage{}, owner{}, value{};
    bool operator==(const Event&) const = default;
};

struct Observation {
    std::vector<Event> events;
    std::vector<std::uint8_t> states;
    unsigned object_entries{};
};

unsigned object_entries{}, frame{}, rng_draws{};
std::vector<Event> events;
unsigned bits(float value) { return std::bit_cast<unsigned>(value); }

void source_service(Cpu& c) {
    const auto arg = c.r[4].w[0];
    switch (c.pc) {
    case 0x138374: {
        const auto flags = ld16(arg);
        const auto remaining = ld16(arg + 2);
        const bool active = flags & 0x100;
        if (active) {
            events.push_back({frame, c.pc, arg - 48, ld32(attached + 208)});
            if (remaining) {
                st32(arg + 16, fp::ee::add(c.fcr31, ld32(arg + 16), bits(4.f)));
                st16(arg + 2, static_cast<std::uint16_t>(remaining - 1));
            } else {
                st16(arg, static_cast<std::uint16_t>((flags & ~0x100) | 0x200));
            }
        }
        break;
    }
    case 0x11e504: // actual attachment leaf invokes both animators
        events.push_back({frame, c.pc, arg, ld32(attached + 208)});
        break;
    case 0x1b427c:
        events.push_back({frame, c.pc, arg - 192, ld32(arg - 192 + 4)});
        break;
    case 0x125e80:
        // The readiness check can publish the mode's completion bit during a tick.
        if (frame % 3 == 2) st64(arg + 144, 0x100000000ull);
        break;
    case 0x125d78:
        events.push_back({frame, c.pc, arg - 192, ld32(arg - 192 + 4)});
        st64(arg + 144, 0);
        break;
    case 0x3d5f00: {
        constexpr std::array<unsigned, 6> draws{255, 7, 88, 130, 254, 88};
        const auto result = draws[rng_draws++ % draws.size()] << 8;
        events.push_back({frame, c.pc, 0, result});
        set32(c.r[2], result);
        break;
    }
    case 0x170be0:
        events.push_back({frame, c.pc, c.r[5].w[0] - 32u, arg});
        break;
    case 0x1b8ad8:
        break; // The fixture uses ambient-only objects for this class.
    case 0x1b1844:
        break; // No secondary script triggers in the translated room.
    default:
        throw std::runtime_error("unexpected room-tick service " + std::to_string(c.pc));
    }
    c.pc = c.r[31].w[0];
}
}

#include "room_tick_aot.inc"

namespace fixture {

void check(bool pass, const char* description) {
    if (!pass) throw std::runtime_error(description);
}

void load_elf(const char* path) {
    std::ifstream in(path, std::ios::binary);
    std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(in)), {});
    check(elf.size() > 0x97a700, "room-tick oracle needs the original ELF");
    const auto word = [&](unsigned offset) { return load<std::uint32_t>(elf.data() + offset); };
    const unsigned phnum = load<std::uint16_t>(elf.data() + 44);
    for (unsigned i = 0; i < phnum; ++i) {
        const auto header = word(28) + 32 * i;
        if (word(header) != 1) continue;
        const auto file = word(header + 4), ram = word(header + 8), length = word(header + 16);
        check(file + length <= elf.size() && ram + length <= kRamSize, "invalid ELF load range");
        std::memcpy(g_ram + ram, elf.data() + file, length);
    }
}

Observation run(bool installed) {
    events.clear();
    object_entries = rng_draws = 0;
    std::memset(g_ram + base, 0, 0x3000);
    constexpr unsigned synthetic_kind = 430;
    st8(0x7ed570 + 40 * synthetic_kind, 0);
    for (auto object : {motion, mode2, mode4, stationary}) {
        st16(object + 172, synthetic_kind);
    }
    for (auto object : {motion, mode2, mode4, stationary, first, last}) st16(object + 48, 0xff);
    st64(motion + 176, enabled | animated);
    st64(mode2 + 176, animated);
    st64(mode4 + 176, enabled | readiness);
    st64(first + 176, enabled);
    st64(last + 176, enabled);
    st64(stationary + 176, enabled);
    st32(first + 212, model_a);
    st32(last + 212, model_b);
    st32(motion + 160, attached);
    st8(motion + 175, 3);
    st16(0x829038 + 20 * 3, 2);
    st16(0x829038 + 20 * 4, std::uint16_t(-1));
    st32(attached + 228, 6);
    st16(motion + 48, 0x100);
    st16(motion + 50, 2);
    st32(motion + 4, bits(1.95f));
    st32(motion + 8, bits(0.25f));
    st32(motion + 16, bits(1.99f));
    st32(motion + 20, bits(0.75f));
    st8(model_b + 33, 125);
    ActiveRoomObjects::Slots slots{};
    slots[2] = stationary;
    slots[7] = motion;
    slots[11] = mode2;
    slots[38] = mode4;
    slots[88] = first;
    slots[130] = slots[254] = last;
    slots[255] = mode2;
    for (unsigned i = 0; i < slots.size(); ++i) st32(table + 4 * i, slots[i]);
    tick::active_room_objects.replace(slots);
    tick::rebuild();
    auto& spatial = at1_room_volume_index::index;
    spatial.rebuild();
    check(spatial.cell({1, 0}).at(7) && !spatial.cell({2, 0}).at(7), "mover starts west of the bucket boundary");

    Observation observation;
    for (frame = 0; frame < 300; ++frame) {
        const auto flags = [&](auto object, auto value) {
            if (installed) tick::write_flags(object, value);
            else st64(object + 176, value);
        };
        const auto anchor = [&](auto object, auto offset, auto value) {
            if (installed && offset == 4) tick::write_extent(object, offset, value);
            else if (installed) tick::write_anchor(object, offset, value);
            else st32(object + offset, value);
        };
        st16(0xA7A7C8, frame >= 16 && frame <= 31 ? 1 : 0);
        if (frame == 2) flags(mode2, enabled | animated);
        if (frame == 4) flags(mode2, animated);
        if (frame == 6) anchor(motion, 4, bits(44.f));
        if (frame == 10) {
            st16(motion + 48, 0x100);
            st16(motion + 50, 1);
            if (installed) tick::changed(motion);
        }
        if (frame == 12) {
            if (installed) tick::write_attachment_progress(attached, 224, 0);
            else st32(attached + 224, 0);
        }
        if (frame == 23) flags(last, 0);
        if (frame == 27) flags(last, enabled);
        if (frame == 40) {
            st8(motion + 175, 4);
            if (installed) tick::changed(motion, true);
        }
        if (frame == 55) {
            anchor(first, 212, model_b);
        }
        Cpu c{};
        c.pc = 0x1b0dcc;
        c.budget = 50;
        set32(c.r[29], stack);
        set32(c.r[31], ret);
        do {
            c.pc &= ~kUnwind;
            if (installed) native::run(c);
            else original::run(c);
        } while (c.pc & kUnwind);
        check(c.pc == ret && c.r[29].w[0] == stack, "room tick return");
        if (installed && frame < 4) {
            const auto cells = at1_room_volume_index::cell_bounds(motion);
            check(spatial.cell({1, 0}).at(7) == (cells.left < 2.0f) &&
                  spatial.cell({2, 0}).at(7) == (cells.right >= 2.0f),
                  "motion must republish its spatial coverage before the next query");
            if (frame == 2) check(spatial.cell({2, 0}).at(7), "fixture mover never crossed its spatial boundary");
        }
        observation.states.insert(observation.states.end(), g_ram + base, g_ram + base + 0x3000);
    }
    observation.events = events;
    observation.object_entries = object_entries;
    return observation;
}

std::array<std::uint32_t, 6> script_translation(bool installed) {
    st32(motion + 4, bits(1.f));
    st32(motion + 8, bits(0.25f));
    st32(motion + 12, bits(2.f));
    st32(motion + 16, bits(1.5f));
    st32(motion + 20, bits(0.75f));
    st32(motion + 24, bits(4.f));
    ActiveRoomObjects::Slots slots{};
    slots[17] = slots[171] = motion;
    tick::active_room_objects.replace(slots);
    auto& spatial = at1_room_volume_index::index;
    spatial.rebuild();
    Cpu c{};
    c.budget = 5000;
    c.pc = 0x1bd84c;
    set32(c.r[4], motion);
    set32(c.r[29], stack);
    set32(c.r[31], ret);
    c.f[12] = bits(20.f);
    c.f[13] = bits(2.f);
    c.f[14] = bits(1.f);
    (installed ? native::run : original::run)(c);
    check(c.pc == ret, "authored room translation did not return");
    if (installed) {
        const auto old_cells = spatial.cell({1, 0});
        const auto new_cells = spatial.cell({21, 2});
        check(old_cells.next(0) == 256 && new_cells.next(0) == 17 && new_cells.next(18) == 171,
              "the script must translate both memberships of one volume");
    }
    return {ld32(motion + 4), ld32(motion + 8), ld32(motion + 12),
            ld32(motion + 16), ld32(motion + 20), ld32(motion + 24)};
}

} // namespace fixture

int main(int argc, char** argv) {
    using namespace fixture;
    check(argc == 2, "ELF path required");
    load_elf(argv[1]);
    auto old = run(false);
    auto installed = run(true);
    check(old.events == installed.events, "observable callback order and shared RNG");
    check(old.states == installed.states, "room bounds, pose, animation and ambient state");
    const auto authored_translation = script_translation(false);
    check(authored_translation == script_translation(true), "script translation changed authored room bounds");
    check(installed.object_entries < old.object_entries / 2, "steady objects still enter the tick");
    check(std::any_of(installed.events.begin(), installed.events.end(), [](const Event& e) {
        return e.stage == 0x170be0 && e.owner == first && e.value == 144;
    }), "ambient position must use the selected slot");
    check(std::none_of(installed.events.begin(), installed.events.end(), [](const Event& e) {
        return e.stage == 0x3d5f00 && e.tick >= 16 && e.tick <= 31;
    }), "ambient pause must not draw RNG");
    check(std::count_if(installed.events.begin(), installed.events.end(), [](const Event& e) {
        return e.stage == 0x11e504 && e.tick == 299;
    }) == 2, "negative attachment step still publishes after clamping");
    std::cout << "room tick PASS " << old.object_entries << " -> " << installed.object_entries << '\n';
}
