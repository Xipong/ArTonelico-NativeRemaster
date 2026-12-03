#include "at1_field_interaction.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>
#include <vector>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
bool preempt(Cpu &) { throw std::runtime_error("unexpected interaction oracle yield"); }
std::uint8_t slow_ld8(unsigned) { throw std::runtime_error("device byte read"); }
std::uint16_t slow_ld16(unsigned) { throw std::runtime_error("device short read"); }
std::uint32_t slow_ld32(unsigned) { throw std::runtime_error("device word read"); }
std::uint64_t slow_ld64(unsigned) { throw std::runtime_error("device long read"); }
void slow_ld128(unsigned, Reg128 &) { throw std::runtime_error("device vector read"); }
void slow_st8(unsigned, std::uint8_t) { throw std::runtime_error("device byte write"); }
void slow_st16(unsigned, std::uint16_t) { throw std::runtime_error("device short write"); }
void slow_st32(unsigned, std::uint32_t) { throw std::runtime_error("device word write"); }
void slow_st64(unsigned, std::uint64_t) { throw std::runtime_error("device long write"); }
void slow_st128(unsigned, const Reg128 &) { throw std::runtime_error("device vector write"); }
void breakpoint(Cpu &, unsigned) { throw std::runtime_error("source math breakpoint"); }
void ctc2(Cpu &c, std::uint32_t i, std::uint32_t value) {
    if (i != 22) throw std::runtime_error("unexpected VU register");
    c.vu0.q = value;
}
std::uint32_t cfc2(Cpu &c, std::uint32_t i) {
    if (i != 22) throw std::runtime_error("unexpected VU register");
    return c.vu0.q;
}
}

namespace fixture { unsigned accepted_actions{}; }

#include "field_interaction_aot.inc"

namespace fixture {
using namespace ps2;
namespace field = at1_field_interaction;
namespace registry = at1_scene_registry;
constexpr std::uint32_t player = 0xd0ad50, actor_a = 0x1520000, actor_b = 0x1520200;
constexpr std::uint32_t companion_a = 0xd0af00, companion_b = 0xd0b0d0;
constexpr std::uint32_t trigger = 0x1550000, stack = 0x1f00000, ret = 0x100000;
constexpr std::array scene{player, actor_a, actor_b, companion_a, companion_b};
using Bytes = std::array<std::array<std::uint8_t, registry::actor_bytes>, scene.size()>;

void check(bool pass, const char *description) {
    if (!pass) throw std::runtime_error(description);
}

void load_elf(const char *path) {
    std::ifstream in(path, std::ios::binary);
    std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(in)), {});
    check(elf.size() > 0x97a700, "interaction oracle needs the original ELF");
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

unsigned original_direction(float dx, float dz) {
    Cpu c{};
    c.pc = 0x3cd168;
    c.budget = 10000;
    set32(c.r[29], stack);
    set32(c.r[31], ret);
    c.f[12] = std::bit_cast<unsigned>(dx);
    c.f[13] = std::bit_cast<unsigned>(dz);
    oracle::run(c);
    check(c.pc == ret, "authored atan2 return");
    constexpr std::array sectors{6u, 7u, 8u, 1u, 2u, 3u, 4u, 5u};
    for (unsigned i = 0; i < sectors.size(); ++i) {
        if (fp::key(c.f[0]) < fp::key(ld32(0xa78b74 + i * 4))) return sectors[i];
    }
    return 6;
}

void sector_edges() {
    // Both sides of the actual retail direction transitions, including the
    // quadrant asymmetry and +1 denominator special case in source atan2.
    for (unsigned quadrant = 0; quadrant < 4; ++quadrant) {
        auto const &cut = field::quadrants[quadrant];
        for (auto boundary : {cut.first_ratio, cut.second_ratio}) {
            for (std::uint32_t bits = boundary - 192; bits <= boundary + 192; ++bits) {
                for (float scale : {0.25f, 1.f, 16.f, 31.7f}) {
                    const float dx = std::bit_cast<float>(bits) * (quadrant & 1 ? -scale : scale);
                    const float dz = quadrant & 2 ? -scale : scale;
                    const auto dir = field::direction(std::bit_cast<unsigned>(dx), std::bit_cast<unsigned>(dz));
                    check(dir == original_direction(dx, dz), "authored directional threshold");
                }
            }
        }
    }
    for (float dx : {-0.f, 0.f, -1.f, 1.f}) {
        for (float dz : {-0.f, 0.f, -1.f, 1.f}) {
            check(field::direction(std::bit_cast<unsigned>(dx), std::bit_cast<unsigned>(dz)) ==
                  original_direction(dx, dz), "axis orientation");
        }
    }
}

void pose(std::uint32_t actor, std::array<float, 3> pos) {
    for (unsigned axis = 0; axis < pos.size(); ++axis) {
        st32(actor + 96 + 4 * axis, std::bit_cast<unsigned>(pos[axis]));
    }
}

struct Setup {
    std::array<float, 3> one{};
    std::array<float, 3> two{};
    unsigned direction{2};
    bool pressed{true};
    bool scripted{};
    bool blocker{};
    bool register_second{};
    bool companions{};
};

struct Result {
    Bytes actors;
    unsigned pc, speaker, plays;
    bool operator==(const Result &) const = default;
};

Result run(bool native, const Setup &scenario) {
    constexpr unsigned old_registry = 0xd11e20;
    constexpr unsigned poison = 0x42424242;
    for (const auto actor : scene) std::memset(g_ram + actor, 0, registry::actor_bytes);
    registry::actors.clear();
    for (unsigned i = 0; i < registry::slot_count; ++i) st32(old_registry + 4 * i, native ? poison : 0);
    const auto setup = [&](unsigned slot, std::uint32_t address) {
        if (native) registry::actors.set(slot, address);
        else st32(old_registry + 4 * slot, address);
    };
    setup(0, player);
    setup(5, actor_a);
    if (scenario.register_second) setup(17, actor_b);
    if (scenario.companions) {
        setup(1, companion_a);
        setup(13, companion_b);
    }
    pose(actor_a, scenario.one);
    pose(actor_b, scenario.two);
    st32(player + 416, (scenario.direction << 4) | 14u);
    st32(player + 212, 2u);
    st16(player + 188, 0x1234);
    st32(actor_a + 416, 0xffu);
    st32(actor_b + 416, 0x77u);
    st16(actor_a + 8, 92);
    st16(actor_b + 8, 5);
    st16(0xd088a0, 0x5c);
    st8(0xd05fc8 + 117 * 8, 1u);
    st8(0xd05fc8 + 118 * 8, 0u);
    st32(0xadea30, scenario.pressed ? 0x2000u : 0u);
    st32(0xd0dbb8, scenario.blocker ? trigger : 0u);
    st64(trigger + 176, 0x1000u);

    Cpu c{};
    set32(c.r[17], player);
    set32(c.r[29], stack);
    set32(c.r[31], ret);
    c.r[15].d[0] = scenario.scripted ? std::uint64_t{1} << 32 : 0;
    c.budget = 1'000'000;
    accepted_actions = 0;
    if (native) native_entry::run(c);
    else original_entry::run(c);
    Result result{{}, c.pc, 0, accepted_actions};
    for (unsigned i = 0; i < scene.size(); ++i) {
        std::memcpy(result.actors[i].data(), g_ram + scene[i], registry::actor_bytes);
        if (ld8(scene[i] + 225) == 5) result.speaker = scene[i];
    }
    if (native) {
        for (unsigned i = 0; i < registry::slot_count; ++i) {
            check(ld32(old_registry + 4 * i) == poison, "action consulted the retired actor table");
        }
    }
    return result;
}

Result compare(const Setup &scenario) {
    const auto expected = run(false, scenario);
    const auto actual = run(true, scenario);
    check(actual == expected, "native NPC interaction result or actor action state diverged");
    return actual;
}

void source_interactions() {
    Setup sample{{0, 0, 40}};
    const auto choice = compare(sample);
    check(choice.speaker == actor_a && choice.pc == 0x1c16bc && choice.plays == 1,
          "normal interaction reaches the action and confirms once");
    sample.pressed = false;
    check(compare(sample).speaker == 0, "selection runs when the user confirms");
    sample.pressed = true;
    sample.blocker = true;
    check(compare(sample).speaker == 0, "field trigger keeps input priority");
    sample.blocker = false;
    sample.scripted = true;
    check(compare(sample).speaker == 0, "scenario owns the current control phase");
    sample.scripted = false;
    sample.register_second = true;
    sample.companions = true;
    sample.two = sample.one;
    check(compare(sample).speaker == actor_a, "static party members and equal-distance tie");
    sample.two = {0, 0, 20};
    check(compare(sample).speaker == actor_b, "closer actor wins");
    sample.one = {0, 100, 40};
    sample.two = {0, 100, 20};
    check(compare(sample).speaker == 0, "vertical distance is part of interaction");

    for (auto bits : {0x42adc74fu, 0x42adc750u, 0x42adc751u, 0x42adc752u}) {
        const auto test_distance = std::bit_cast<float>(bits);
        const auto result = compare(Setup{{0, 0, test_distance}});
        check(result.speaker == (bits <= 0x42adc751 ? actor_a : 0), "radius cutoff");
    }

    std::mt19937 rng(0x1c7934);
    std::uniform_real_distribution<float> coordinate(-96, 96);
    for (unsigned scenario = 0; scenario < 1000; ++scenario) {
        Setup random{{coordinate(rng), coordinate(rng), coordinate(rng)},
                     {coordinate(rng), coordinate(rng), coordinate(rng)},
                     1u + unsigned(rng() % 8u), true, false, false, true, true};
        compare(random);
    }
}
}

int main(int argc, char **argv) {
    try {
        fixture::check(argc == 2, "expected boot ELF");
        fixture::load_elf(argv[1]);
        fixture::sector_edges();
        fixture::source_interactions();
        std::cout << "field interaction PASS\n";
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
