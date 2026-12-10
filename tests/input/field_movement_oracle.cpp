#include "at1_field_movement_source.hpp"
#include "at1_field_coverage_bindings.hpp"
#include "field_terrain.hpp"

void tween(Cpu& c);

void movement_boundary(Cpu& c, unsigned pc, unsigned) {
    switch (pc) {
    case 0x19b110: c.r[2].d[0] = 0xd088a0; break; // Active room
    case 0x19afa8:
        if (c.r[4].d[0] != 1) throw std::runtime_error("unexpected obstacle mask");
        c.r[4].d[0] = 0xd088a0;
        return ps2::at1_field_collision_source::obstacle(c);
    case 0x1bd9c4: break;
    case 0x13843c: return tween(c);
    case 0x194ee0: case 0x194ee8: case 0x194fa0: return; // End of a script command
    default: throw std::runtime_error("unexpected movement call " + std::to_string(pc));
    }
    c.pc = c.r[31].w[0];
}

#include "fixture.hpp"

namespace {
using namespace ps2;
using namespace at1::field_grid;
using namespace ps2::at1_field_movement_source;

using namespace terrain;
constexpr unsigned Width = 5;
constexpr unsigned Actor = 0x1700000, Proposed = Actor + 0x1000, Extra = Proposed + 16;
constexpr unsigned Npc = 0x1710000, RoomObject = 0x1720000, AnotherRoomObject = RoomObject + 0x1000;

Cpu start(bool in_place) {
    Cpu c{};
    c.budget = 1000000;
    c.r[4].w[0] = Map;
    c.r[5].w[0] = Actor;
    c.r[6].w[0] = Actor + 96;
    c.r[7].w[0] = in_place ? Actor + 96 : Proposed;
    c.r[8].w[0] = Extra;
    c.r[29].w[0] = Stack;
    c.r[31].w[0] = Return;
    c.vu0.vf[0].w[3] = 0x3f800000u;
    return c;
}

struct Outcome {
    Position placement, proposal;
    float height, step_control;
    unsigned result;
};

Outcome outcome(const Cpu& c, bool in_place) {
    if (c.pc != Return || c.r[29].w[0] != Stack) throw std::runtime_error("movement did not return");
    return {read_position(Actor + 96), read_position(in_place ? Actor + 96 : Proposed),
            read_float(Extra), read_float(Actor + 1564), c.r[2].w[0]};
}

bool near(float a, float b) { return std::abs(a - b) <= 0.003f; }

bool near(Position a, Position b) {
    return near(a.x, b.x) && near(a.y, b.y) && near(a.z, b.z) && a.w == b.w;
}

void set_room(unsigned object, Bounds bounds, float bottom, float top, unsigned mode, unsigned flags) {
    write_float(object + 4, bounds.left);
    write_float(object + 8, bounds.near);
    write_float(object + 12, bottom);
    write_float(object + 16, bounds.right);
    write_float(object + 20, bounds.far);
    write_float(object + 24, top);
    st16(object + 172, static_cast<std::uint16_t>(mode));
    st32(0x7ed570 + 40 * mode + 36, mode << 21);
    st32(object + 176, flags);
    ps2::at1_room_geometry::geometry.put(object, ps2::at1_room_geometry::load_extent(object + 4));
}

void publish_volumes(const at1::field::ActiveRoomObjects::Slots& slots) {
    for (unsigned slot = 0; slot < slots.size(); ++slot) st32(0xd13e98 + 4 * slot, slots[slot]);
    at1::field::active_room_objects.replace(slots);
    ps2::at1_room_volume_index::index.rebuild();
}

void retraction_enters_another_bucket() {
    constexpr float split = 2 * kCellSize, radius = 16;
    constexpr float initial = split - radius - 4;
    const Position start_position{initial, -3 * kHeightUnit, 1.5f * kCellSize, 1};
    set_room(RoomObject, {(initial - 24) / kCellSize, 1, (initial - 3) / kCellSize, 2}, 2, 5, 1, 0x300);
    set_room(AnotherRoomObject, {(split + 0.25f) / kCellSize, 1, 2.4f, 2}, 2, 5, 1, 0x300);
    at1::field::ActiveRoomObjects::Slots slots{};
    slots[3] = RoomObject;
    slots[93] = AnotherRoomObject;
    publish_volumes(slots);
    const auto candidates = ps2::at1_room_volume_index::index.disk(start_position.horizontal(), radius);
    if (!candidates.at(3) || candidates.at(93)) throw std::runtime_error("fixture needs disjoint broad-phase buckets");
    ps2::at1_scene_registry::actors.set(1, 0);

    st32(Extra + 4, 0);
    write_float(Extra, -1.0f);
    write_float(Actor + 24, radius);
    write_position(Actor + 96, start_position);
    write_position(Proposed, start_position);
    Cpu stock = start(false);
    set32(stock.r[4], Map);
    set32(stock.r[5], Actor);
    set32(stock.r[6], Proposed);
    set32(stock.r[7], Extra + 4);
    set32(stock.r[8], Extra);
    original::movement(stock, 0x1b1238);

    LiveVolumes volumes(Actor, read_field(Map));
    const FieldMovement movement(volumes, read_field(Map), clip_rules(), read_actor(Actor), false);
    float height = -1;
    bool corrected = false;
    auto candidate = start_position;
    volumes.resolve_contacts(movement, candidate, height, corrected, [](float, bool) { return false; });
    const auto expected = read_position(Proposed);
    if (!corrected || !ld32(Extra + 4) || !near(candidate, expected) || expected.x >= split - radius + 1) {
        throw std::runtime_error("a contact after retraction was lost or reordered");
    }
}
}

#include "hotaru_refusal.inc"

int main(int argc, char** argv) {
    check(argc == 2 || argc == 4, "expected ELF and optional EVD433 and Q01 GMD");
    ee_fixture::load_retail_payload(argv[1], g_ram, 9974324);
    if (argc == 4) {
        refusal(argv);
        return 0;
    }
    initialize_map<Width>();
    set_cell<Width>(0,0,{{8,3,3},{4,5,5},{0,10,10}});
    set_cell<Width>(1,0,{{12,0,0},{0x80 | 17,3,7},{0,10,10}});
    set_cell<Width>(0,1,{{16,1,1},{18,0,7},{0,10,10}});
    set_cell<Width>(1,1,{{0x60 | 19,7,3},{12,6,6}});
    set_cell<Width>(2,0,{{0x40 | 6,0,6},{7,3,7}});
    set_cell<Width>(2,1,{{0x20 | 1,3,5},{0x40 | 13,0,5}});
    set_cell<Width>(2,2,{{20,4,0},{0,8,8}});
    set_cell<Width>(2,3,{{3,1,1},{0x40 | 4,0,0}});
    set_cell<Width>(3,3,{{0x40 | 17,5,8},{0x60 | 17,8,9}});
    set_cell<Width>(3,4,{{0x40 | 9,5,5},{0x40 | 10,8,9}});
    set_cell<Width>(4,3,{{0x20 | 11,2,5},{0x60 | 14,3,6},{0x80 | 15,0,8}});
    set_cell<Width>(4,4,{{0x20 | 2,3,9},{0x20 | 5,6,9}});
    collision_owner().reset();
    st16(Actor + 14, 3);
    st16(Npc + 14, 2);
    write_position(Npc + 96, {2.4f * kCellSize, -3 * kHeightUnit, 1.4f * kCellSize});
    write_position(Npc + 32, {2.4f * kCellSize, 0, 1.4f * kCellSize});
    unsigned mismatches = 0;
    for (unsigned dynamics = 0; dynamics != 10; ++dynamics) {
        const auto direction = dynamics & ~1u;
        const auto mode = (dynamics >> 1u) & 3u;
        st32(Npc + 416, direction ? (direction << 8u) | 2u : 0u);
        set_room(RoomObject, {1, 0, 2, 1}, 2, 5, mode, 0x700);
        set_room(AnotherRoomObject, {2, 1, 3, 2}, 0, 4, (mode + 1) & 3u, 0x300);
        st32(0xd11e20 + 4, dynamics & 1 ? Npc : 0u);
        ps2::at1_scene_registry::actors.set(1, dynamics & 1 ? Npc : 0u);
        at1::field::ActiveRoomObjects::Slots room{};
        room[3] = dynamics & 2 ? RoomObject : 0u;
        room[93] = dynamics & 2 ? AnotherRoomObject : 0u;
        for (unsigned slot = 100; slot < 138; ++slot) {
            const auto distant = AnotherRoomObject + 0x1000 * (slot - 99);
            float place = float(slot) * 2;
            set_room(distant, {place, -place, place + 1, -place + 1}, 0, 4, 1, 0x700);
            room[slot] = distant;
        }
        publish_volumes(room);
        const auto local = ps2::at1_room_volume_index::index.disk({kCellSize, kCellSize}, 16);
        if (local.count(100, 138)) throw std::runtime_error("the movement probe opened a distant volume");
        for (const float x : {-0.20f,0.12f,0.49f,0.85f,1.05f,1.3f,1.85f,2.1f,2.70f,3.8f,4.4f}) {
            for (const float z : {-0.17f,0.09f,0.50f,0.89f,1.02f,1.24f,1.76f,2.56f,3.19f,3.94f,4.3f}) {
                for (const unsigned tier : {0u,3u,7u,11u}) {
                    for (const bool alias : {false,true}) {
                        auto cpu = start(alias);
                        const auto make_actor = [&](bool airborne, bool skip_support) {
                            const float y = source_height_step(float(tier));
                            const Position proposed{x * kCellSize, y, z * kCellSize, 2.0f};
                            const Position before = alias ? proposed : Position{proposed.x - 12, y, proposed.z + 7, 1.0f};
                            write_position(Actor + 96, before);
                            write_position(Proposed, proposed);
                            write_float(Actor + 24, 16.0f);
                            write_float(Actor + 1556, y);
                            write_float(Actor + 1560, y - 2 * kHeightUnit);
                            write_float(Actor + 1564, -2.0f);
                            write_float(Actor + 1568, airborne ? 3.0f : 0.0f);
                            st32(Actor + 1596, skip_support ? 1u : 0u);
                            write_float(Extra, -1.0f);
                        };
                        for (const bool airborne : {false, true}) {
                            const bool skip_support = airborne && alias;
                            make_actor(airborne, skip_support);
                            auto stock = cpu;
                            original::movement(stock, 0x1a3b4c);
                            const auto expected = outcome(stock, alias);
                            make_actor(airborne, skip_support);
                            auto native = cpu;
                            sweep(native);
                            const auto actual = outcome(native, alias);
                            if (actual.result != expected.result || !near(actual.placement, expected.placement) ||
                                !near(actual.proposal, expected.proposal) || !near(actual.height, expected.height) ||
                                actual.step_control != expected.step_control) {
                                if (++mismatches <= 20) std::cerr << "position " << x << "," << z << " tier " << tier
                                          << " alias " << alias << " airborne " << airborne << " volumes " << dynamics
                                          << " expected pos " << expected.proposal.x << "," << expected.proposal.y << "," << expected.proposal.z
                                          << " actual " << actual.proposal.x << "," << actual.proposal.y << "," << actual.proposal.z
                                          << " support " << expected.height << "/" << actual.height
                                          << " result " << expected.result << "/" << actual.result << '\n';
                            }
                        }
                    }
                }
            }
        }
    }
    if (mismatches) throw std::runtime_error(std::to_string(mismatches) + " native field motion differences");
    retraction_enters_another_bucket();
}
