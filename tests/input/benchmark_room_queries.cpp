// Compile this same source against both revisions with -O3 -std=c++20
// -ffp-contract=off and include native/, upstream/runtime/runtime/include/,
// and upstream/runtime/engine/include/. Measures the gameplay broad phase.
#include "at1_room_objects_source.hpp"

#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <random>
#include <string_view>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{};
alignas(16) std::uint8_t g_spr[kScratchpadSize]{};
std::uint32_t slow_ld32(std::uint32_t) { std::abort(); }
bool preempt(Cpu&) { std::abort(); }
}

namespace {
namespace geo = ps2::at1_room_geometry;
namespace source = ps2::at1_room_objects_source;
using at1::field::active_room_objects;
using at1::field::ActiveRoomObjects;
using ps2::at1_room_volume_index::index;

enum class Probe { translated, support, wide_support };

geo::Extent extent(float x, float z, float width) {
    return {{std::bit_cast<std::uint32_t>(x), std::bit_cast<std::uint32_t>(z), 0,
             std::bit_cast<std::uint32_t>(x + width), std::bit_cast<std::uint32_t>(z + width), 0}};
}

void run(const char* name, Probe probe, bool move_query) {
    const auto start = std::clock();
    ActiveRoomObjects::Slots slots{};
    std::mt19937 rng(567);
    for (unsigned i = 0; i < slots.size(); ++i) {
        if (rng() % 4 == 0) continue;
        slots[i] = 0x410000 + 0x400 * i;
        const auto x = int(rng() % 100) - 50;
        const auto z = int(rng() % 100) - 50;
        geo::geometry.put(slots[i], extent(float(x), float(z), float(4 + rng() % 12)));
    }
    slots[0] = 0x410000;
    geo::geometry.put(slots[0], extent(-4, 5, 6));
    active_room_objects.replace(slots);
    index.rebuild();

    std::uint64_t digest = 0;
    constexpr int frames = 25000;
    for (int frame = 0; frame < frames; ++frame) {
        const auto moving = slots[frame % slots.size()];
        if (moving) {
            geo::geometry.put(moving, extent(float(frame % 17 - 6), float(frame % 13 - 7), 6));
            index.changed(moving);
        }
        ps2::Cpu cpu{};
        cpu.r[18].w[0] = cpu.r[20].w[0] = slots[0];
        cpu.f[21] = std::bit_cast<std::uint32_t>(float(frame % 3));
        cpu.f[22] = std::bit_cast<std::uint32_t>(float(frame % 5));
        ps2::store(ps2::g_ram + slots[0] + 96, float(frame % 127 - 63));
        ps2::store(ps2::g_ram + slots[0] + 104, float(frame % 173 - 86));
        ps2::store(ps2::g_ram + slots[0] + 24, probe == Probe::wide_support ? 1000.f : 90.f);
        cpu.budget = 10000;
        auto& slot = cpu.r[16].w[0];
        for (slot = 0; slot < 255; ++slot) {
            if (move_query) {
                cpu.f[21] = std::bit_cast<std::uint32_t>(float((int(slot) + frame) % 31 - 15));
                ps2::store(ps2::g_ram + slots[0] + 96, float((int(slot) + frame) % 151 - 75));
            }
            if (probe == Probe::translated) source::skip_outside_translated_room(cpu);
            else source::skip_outside_actor_support(cpu);
            digest = digest * 31 + slot;
        }
        digest = digest * 31 + cpu.budget;
    }
    source::retire_timeline();
    const auto ms = 1000.0 * (std::clock() - start) / CLOCKS_PER_SEC;
    std::printf("%s %.3f ms digest %016llx\n", name, ms, static_cast<unsigned long long>(digest));
}
}

int main(int argc, char** argv) {
    const bool move_query = argc == 2 && std::string_view(argv[1]) == "--move-at-callback";
    if (argc != 1 && !move_query) return 1;
    run("translated", Probe::translated, move_query);
    run("support", Probe::support, move_query);
    run("wide_support", Probe::wide_support, move_query);
}
