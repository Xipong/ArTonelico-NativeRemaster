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

#define AT1_FIXTURE_ABORT_MMIO
#include "../fixtures/ee_ram_only.hpp"
namespace ps2 {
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

void stable_coverage() {
    ActiveRoomObjects::Slots slots{};
    for (unsigned i = 0; i < slots.size(); ++i) {
        slots[i] = 0x410000 + 0x400 * i;
        geo::geometry.put(slots[i], extent(float(i % 16) * 2 + 0.25f,
                                         float(i / 16) * 2 + 0.25f, 0.5f));
    }
    active_room_objects.replace(slots);
    index.rebuild();
    const auto probe = extent(3, 5, 6);
    const auto start = std::clock();
    std::uint64_t digest = 0;
    for (unsigned update = 0; update < 250000; ++update) {
        const auto slot = update % slots.size();
        // The narrow-phase shape changes, while both bucket intervals stay
        // identical. All three existing probes can retain their membership.
        auto next = extent(float(slot % 16) * 2 + 0.25f + float(update & 1) * 0.125f,
                           float(slot / 16) * 2 + 0.25f, 0.5f);
        next.planes[static_cast<unsigned>(geo::Plane::Top)] = std::bit_cast<std::uint32_t>(float(update));
        geo::geometry.put(slots[slot], next);
        index.changed(slots[slot]);
        for (const auto mask : {index.cell({4, 6}, 8), index.disk({300, 450}, 150),
                                index.translated(probe, std::bit_cast<std::uint32_t>(2.f), 0)})
            for (const auto word : mask.words) digest = digest * 31 + word;
    }
    const auto ms = 1000.0 * (std::clock() - start) / CLOCKS_PER_SEC;
    source::retire_timeline();
    std::printf("stable_coverage %.3f ms digest %016llx\n", ms, static_cast<unsigned long long>(digest));
}
}

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--stable-coverage") {
        stable_coverage();
        return 0;
    }
    const bool move_query = argc == 2 && std::string_view(argv[1]) == "--move-at-callback";
    if (argc != 1 && !move_query) return 1;
    run("translated", Probe::translated, move_query);
    run("support", Probe::support, move_query);
    run("wide_support", Probe::wide_support, move_query);
}
