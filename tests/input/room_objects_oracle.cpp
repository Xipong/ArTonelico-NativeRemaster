#include "at1_room_objects_source.hpp"
#include "../fixtures/ee_ram_only.hpp"
#include "../fixtures/retail_ee_image.hpp"

#include <fstream>
#include <initializer_list>
#include <stdexcept>
#include <tuple>
#include <utility>
#include <vector>

namespace {

constexpr std::uint32_t OldTable = 0x00D13E98, Room = 0x1200000, Stack = 0x1700000;
constexpr std::uint32_t Return = 0x100100, A = 0x1400000, B = A + 0x400, C = B + 0x400;
constexpr std::uint32_t Actor = 0x1600000, TriggerObject = C + 0x400, Floor = Actor + 0x1000;
std::vector<std::uint32_t> visits;
std::vector<std::pair<std::uint32_t, std::uint32_t>> callbacks;
bool yield_once;
bool move_on_refill;
bool installed_contact;
bool trace_receivers;
std::uint32_t evaluating_room;

void check(bool valid, const char* message) {
    if (!valid) throw std::runtime_error(message);
}

void set_extent(std::uint32_t room, float left, float near, float bottom, float right, float far, float top,
                bool raw = true) {
    using namespace ps2;
    const at1_room_geometry::Extent extent{{
        std::bit_cast<std::uint32_t>(left), std::bit_cast<std::uint32_t>(near),
        std::bit_cast<std::uint32_t>(bottom), std::bit_cast<std::uint32_t>(right),
        std::bit_cast<std::uint32_t>(far), std::bit_cast<std::uint32_t>(top)}};
    if (raw) {
        for (unsigned i = 0; i < extent.planes.size(); ++i) st32(room + 4 + 4 * i, extent.planes[i]);
    }
    at1_room_geometry::geometry.put(room, extent);
    at1_room_volume_index::index.changed(room);
}

}

namespace ps2 {

bool g_watch_on = false;
std::uint32_t g_watch_base{}, g_watch_end{};
void watch_hit(std::uint32_t, std::uint32_t, const char*) { throw std::runtime_error("unexpected RAM watch"); }
void breakpoint(Cpu&, unsigned) { throw std::runtime_error("unexpected room breakpoint"); }
std::uint32_t cfc2(Cpu& c, std::uint32_t reg) {
    check(reg == 22, "unexpected projectile VU register");
    return c.vu0.q;
}
bool preempt(Cpu& c) {
    c.budget = 100000;
    if (std::exchange(move_on_refill, false)) {
        using at1_room_geometry::Plane;
        if (installed_contact) {
            at1_room_tick_source::write_extent(A, Plane::Left, std::bit_cast<std::uint32_t>(3.15f));
            at1_room_tick_source::write_extent(A, Plane::Right, std::bit_cast<std::uint32_t>(4.15f));
            at1_room_volume_index::index.changed(A);
        } else {
            st32(A + 4, std::bit_cast<std::uint32_t>(3.15f));
            st32(A + 16, std::bit_cast<std::uint32_t>(4.15f));
        }
    }
    return std::exchange(yield_once, false);
}

}

void room_call(ps2::Cpu&, unsigned, unsigned);
#include "stock/fixture.hpp"
#include "installed/fixture.hpp"

namespace {
using namespace ps2;

void projection(Cpu& c, unsigned pc) {
    if (trace_receivers) {
        check(pc == 0x1a6060, "support fixture was expected to return a projection on the first attempt");
        callbacks.emplace_back(evaluating_room, ld32(c.r[5].w[0]));
        if (callbacks.size() == 1) set_extent(C, 2.01f, 0.f, 0.f, 2.4f, 1.f, 6.f, !installed_contact);
        set32(c.r[2], 1);
    } else {
        const auto shape = c.r[5].w[0], position = c.r[4].w[0];
        const auto real = [](auto address) { return std::bit_cast<float>(ld32(address)); };
        const auto x = real(position), z = real(position + 8);
        set32(c.r[2], x >= real(shape) && x <= real(shape + 32) &&
                     z >= real(shape + 8) && z <= real(shape + 24));
    }
}
}

void room_call(ps2::Cpu& c, unsigned pc, unsigned depth) {
    using namespace ps2;
    switch (pc) {
    case 0x1bca88: case 0x1bd1f8: break;
    case 0x1bd2ec: visits.push_back(c.r[4].w[0]); break;
    case 0x1bcc60: case 0x1bd3a4: case 0x1bd4d4:
        visits.push_back(c.r[4].w[0]);
        if (trace_receivers) {
            evaluating_room = c.r[4].w[0];
            break;
        }
        check(pc == 0x1bcc60, "unexpected room object receiver");
        c.pc = c.r[31].w[0];
        return;
    case 0x1a6060: case 0x1a6210:
        projection(c, pc);
        c.pc = c.r[31].w[0];
        return;
    case 0x19fc5c:
        callbacks.emplace_back(c.r[4].w[0], c.r[5].w[0]);
        if (callbacks.size() == 1) set_extent(TriggerObject, 30.f, 0.1f, 2.f, 30.5f, 0.9f, 4.f, !installed_contact);
        c.pc = c.r[31].w[0];
        return;
    case 0x1b2ed8:
        check(c.r[4].w[0] == 36u, "unexpected room-event queue command");
        callbacks.emplace_back(c.r[5].w[0], ld32(c.r[6].w[0] + 4));
        if (callbacks.size() == 1) set_extent(C, 3.25f, 0.25f, 0.f, 4.25f, 1.25f, 4.f, !installed_contact);
        c.pc = c.r[31].w[0];
        return;
    case 0x199e38: case 0x19b074:
        set32(c.r[2], 1); // Prepositioned cells and no terrain obstruction.
        c.pc = c.r[31].w[0];
        return;
    default: throw std::runtime_error("unexpected room call " + std::to_string(pc));
    }
    (installed_contact ? installed::contact : installed_raw::contact)(c, pc, depth);
}

namespace {
using namespace ps2;

Cpu cpu(std::uint32_t argument = 0) {
    Cpu c{};
    c.r[4].w[0] = argument;
    c.r[29].w[0] = Stack;
    c.r[31].w[0] = Return;
    c.budget = 100000;
    return c;
}

void assign(std::initializer_list<std::pair<unsigned, std::uint32_t>> records) {
    for (unsigned i = 0; i < 256; ++i) st32(Room + 4 + 4 * i, 0);
    for (auto [slot, object] : records) st32(Room + 4 + slot * 4, object);
    auto c = cpu(Room);
    installed_raw::membership(c, 0x1B2DA8);
    auto n = cpu(Room);
    installed::membership(n, 0x1B2DA8);
    check(n.pc == Return, "native room activation did not return to the room loader");
}

std::vector<std::uint32_t> support(bool host, bool suspend = false) {
    auto c = cpu(Actor);
    st32(Actor + 24, std::bit_cast<std::uint32_t>(80000.f));
    visits.clear();
    auto caller = host ? installed::membership : installed_raw::membership;
    if (suspend) {
        c.budget = 40;
        yield_once = true;
    }
    caller(c, 0x1B16A8, 0);
    if (suspend) {
        check(c.pc == (0x1B16E0 | kUnwind), "support missed the scheduler boundary");
        caller(c, c.pc & ~kUnwind, 0);
    }
    check(c.pc == Return, "support receiver did not return");
    return visits;
}

std::pair<unsigned, unsigned> interaction_cell(bool host, unsigned address, bool suspend = false, bool move = false) {
    installed_contact = host;
    auto c = cpu();
    const auto frame = Stack - 128;
    const auto result = Room + 1032;
    st32(result, 0);
    for (unsigned offset : {0, 8, 16, 28}) {
        st32(frame + offset, 3);
        st32(frame + offset + 4, 0);
    }
    st32(frame + 24, result);
    st32(frame + 36, 6);
    st64(frame + 120, Return);
    set32(c.r[18], 0xd11e20);
    set32(c.r[19], 1);
    set32(c.r[20], 40);
    set32(c.r[21], 0x7ed570);
    set32(c.r[29], frame);
    if (suspend || move) {
        c.budget = 16;
        yield_once = suspend;
        move_on_refill = move;
    }
    visits.clear();
    auto run = host ? installed::membership : installed_raw::membership;
    run(c, address, 0);
    if (suspend) {
        check(c.pc == (address | kUnwind), "room interaction passed its scheduler boundary");
        run(c, address, 0);
    }
    check(c.pc == Return && c.r[2].w[0] == 1, "room interaction did not return a blocker");
    return {ld32(result), unsigned(visits.size())};
}

struct Work {
    std::vector<std::pair<std::uint32_t, std::uint32_t>> callbacks;
    std::array<std::uint32_t, 8> floor{};
    unsigned visited{};
};

void check_other_owned_predicates() {
    using namespace at1::field_grid;
    set_extent(B, 1.f, 1.f, 2.f, 2.f, 2.f, 4.f);
    st32(B + 176, 0x700);
    st16(B + 172, 2);
    st32(0x7ed570 + 40 * 2 + 36, 1u << 21);
    st32(Actor + 96, std::bit_cast<std::uint32_t>(1.5f * kCellSize));
    st32(Actor + 100, std::bit_cast<std::uint32_t>(-8 * kHeightUnit));
    st32(Actor + 104, std::bit_cast<std::uint32_t>(1.5f * kCellSize));
    const auto query = [](bool host) {
        installed_contact = host;
        auto stand = cpu(B);
        set32(stand.r[5], Actor);
        room_call(stand, 0x1bca88, 0);
        auto wall = cpu(B);
        set32(wall.r[5], 1);
        set32(wall.r[6], 1);
        set32(wall.r[7], 2);
        set32(wall.r[8], 5);
        room_call(wall, 0x1bd1f8, 0);
        return std::pair{stand.r[2].w[0], wall.r[2].w[0]};
    };
    const auto retail = query(false);
    check(retail == std::pair{0u, 1u}, "fixture missed the two remaining owned geometry predicates");
    // Switched readers must see the real extent after the unused RAM fields change.
    for (unsigned offset : {4, 8, 16, 20}) st32(B + offset, std::bit_cast<std::uint32_t>(50.f));
    check(query(true) == retail, "a room obstacle predicate still consumes the guest extent");
}

Work scripted_volume_query(unsigned entry, bool host) {
    using namespace at1::field_grid;
    auto c = cpu();
    trace_receivers = true;
    installed_contact = host;
    const auto set_kind = [](unsigned flags, unsigned properties) {
        for (auto object : {A, B, C}) {
            st16(object + 172, 2);
            st32(object + 176, flags);
            st32(object + 164, object + 0x200);
            st16(object + 0x200, static_cast<std::uint16_t>((object - A) >> 10));
            st16(object + 0x202, 60); // Authored link type admitting any source volume.
        }
        st32(0x7ed570 + 40 * 2 + 36, properties);
    };
    set_extent(A, -25.f, 0.f, 0.f, -24.f, 1.f, 4.f);
    switch (entry) {
    case 0x1B16A8: {
        set_kind(0x100, 1u << 30);
        set_extent(B, 1.f, 0.f, 0.f, 1.85f, 1.f, 4.f);
        set_extent(C, 20.f, 0.f, 0.f, 21.f, 1.f, 6.f);
        st32(Actor + 24, std::bit_cast<std::uint32_t>(16.f));
        st32(Actor + 96, std::bit_cast<std::uint32_t>(2 * kCellSize - 20));
        st32(Actor + 100, std::bit_cast<std::uint32_t>(-8 * kHeightUnit));
        st32(Actor + 104, std::bit_cast<std::uint32_t>(kCellSize / 2));
        set32(c.r[4], Actor);
        set32(c.r[5], Floor);
        set32(c.r[6], Floor + 16);
        for (unsigned i = 0; i < 8; ++i) st32(Floor + 4 * i, 0);
        break;
    }
    case 0x1B1730:
        set_kind(0x100, 1u << 23);
        set_extent(B, 3.1f, 0.2f, 0.f, 4.2f, 1.3f, 4.f);
        set_extent(C, 20.f, 0.f, 0.f, 21.f, 1.f, 4.f);
        c.f[12] = std::bit_cast<std::uint32_t>(3.1f);
        c.f[13] = std::bit_cast<std::uint32_t>(0.25f);
        c.f[14] = std::bit_cast<std::uint32_t>(-2.f);
        break;
    case 0x1B1844:
        set_kind(0x100, 4u << 16);
        set_extent(TriggerObject, 1.f, 0.1f, 2.f, 1.5f, 0.9f, 4.f);
        set_extent(B, 1.1f, 0.f, 1.f, 1.4f, 1.f, 5.f);
        set_extent(C, 50.1f, 0.f, 1.f, 50.4f, 1.f, 5.f);
        set32(c.r[4], TriggerObject);
        c.f[12] = std::bit_cast<std::uint32_t>(20.f);
        break;
    default: throw std::runtime_error("unexpected script query entry");
    }
    assign({{12, A}, {61, B}, {69, C}});
    if (host) {
        for (auto object : {A, B, C, TriggerObject}) {
            for (unsigned offset = 4; offset <= 24; offset += 4)
                st32(object + offset, std::bit_cast<std::uint32_t>(-100.f));
        }
    }
    visits.clear();
    callbacks.clear();
    (host ? installed::membership : installed_raw::membership)(c, entry, 0);
    check(c.pc == Return && c.r[29].w[0] == Stack, "room volume query did not return");
    Work work{callbacks, {}, unsigned(visits.size())};
    if (entry == 0x1B16A8) {
        for (unsigned i = 0; i < work.floor.size(); ++i) work.floor[i] = ld32(Floor + 4 * i);
    }
    trace_receivers = false;
    return work;
}


void check_projectile_volume() {
    constexpr auto Shot = Actor + 0x400, Position = Shot + 0x200, Hit = Position + 0x10;
    const auto put = [](std::uint32_t address, float value) {
        st32(address, std::bit_cast<std::uint32_t>(value));
    };
    const auto trace = [&](bool native, float x, float y, std::uint32_t flags) {
        constexpr float z = 22.075f * at1::field_grid::kCellSize;
        set_extent(A, 31.f, 21.8f, 4.4f, 33.2f, 22.8f, 12.4f, !native);
        if (native) {
            // The old planes are now other guest fields, not even plausible floats.
            for (unsigned i = 0; i < 6; ++i) st32(A + 4 + i * 4, i % 2 ? 1u : 0x013dce02u);
        }
        st32(A + 176, flags);
        put(Shot + 24, 24.9f);
        put(Shot + 96, x);
        put(Shot + 100, y - 31.95f);
        put(Shot + 104, z);
        put(Position, x);
        put(Position + 4, y);
        put(Position + 8, z);
        st32(Hit, 0);
        auto c = cpu(A);
        c.r[5].w[0] = Shot;
        c.r[6].w[0] = Position;
        c.r[7].w[0] = Hit;
        (native ? installed::projectile : installed_raw::projectile)(c, 0x1bb848, 0);
        check(c.pc == Return && c.r[29].w[0] == Stack, "projectile volume changed the return boundary");
        return std::array{c.r[2].w[0], ld32(Hit), ld32(Shot + 100), ld32(Position + 4)};
    };
    constexpr float x = 32.5f * at1::field_grid::kCellSize;
    for (const auto [px, y, flags, expected] : {
            std::tuple{x, -66.1f, 0x301u, A},        // projectile inside the destructible panel
            std::tuple{x, -240.f, 0x301u, 0u},       // above the vertical extent
            std::tuple{x + 240.f, -66.1f, 0x301u, 0u}, // beside the panel
            std::tuple{x, -66.1f, 0x101u, 0u},       // scenery that doesn't receive projectile hits
            std::tuple{x, -66.1f, 0x201u, 0u}}) {    // inactive volume
        const auto stock = trace(false, px, y, flags);
        check(stock[1] == expected && stock[0] == (expected != 0), "stock projectile fixture missed its expected branch");
        if (trace(true, px, y, flags) != stock) {
            throw std::runtime_error("projectile contact disagrees with retail for flags " + std::to_string(flags) +
                                     " at x=" + std::to_string(px) + ", y=" + std::to_string(y));
        }
    }
}

}

int main(int argc, char** argv) {
    check(argc == 2, "retail ELF required");
    ee_fixture::load_retail_payload(argv[1], g_ram);
    const auto set_extent = [](auto room, float left) {
        st32(room + 4, std::bit_cast<std::uint32_t>(left));
        st32(room + 8, std::bit_cast<std::uint32_t>(0.f));
        st32(room + 16, std::bit_cast<std::uint32_t>(left + 1.f));
        st32(room + 20, std::bit_cast<std::uint32_t>(1.f));
        at1_room_geometry::geometry.put(room, at1_room_geometry::load_extent(room + 4));
    };
    auto& spatial = at1_room_volume_index::index;
    set_extent(A, 1.0f);
    set_extent(B, 20.0f);
    set_extent(C, 30.0f);
    assign({{61, A}, {64, B}, {255, C}});
    check(spatial.cell({1, 0}).next(0) == 61, "activation did not index authored bounds");
    const auto shifted = [&](float dx) {
        auto c = cpu();
        set32(c.r[18], A);
        set32(c.r[16], 62);
        c.f[22] = std::bit_cast<std::uint32_t>(dx);
        at1_room_objects_source::skip_outside_translated_room(c);
        return c.r[16].w[0];
    };
    check(shifted(19.f) == 64 && shifted(29.f) == 255, "translated query lost its changed destination");
    set_extent(B, 30.0f);
    spatial.changed(B);
    check(shifted(29.f) == 64, "translated query skipped an object moved by a callback");
    set_extent(B, 20.0f);
    spatial.changed(B);

    const auto retail_support = support(false, true);
    check(retail_support == std::vector<std::uint32_t>({A, B, C}), "fixture missed ordered slots");

    for (unsigned i = 0; i < 256; ++i) st32(OldTable + 4 * i, C);
    check(support(true, true) == retail_support, "native support lost source order across a yield");

    assign({{1, A}, {20, C}, {135, A}});
    for (auto key : {0u, A, B, C}) {
        auto a = cpu(key), b = cpu(key);
        installed_raw::membership(a, 0x1B23E4);
        installed::membership(b, 0x1B23E4);
        check(b.r[2].d[0] == a.r[2].d[0], "script lookup changed the first matching slot");
    }

    state::Writer saved;
    at1_room_objects_source::state(saved);
    auto retire = cpu();
    installed::membership(retire, 0x1B0B04);
    check(support(true).empty(), "retirement left live room objects");
    check(spatial.cell({1, 0}).next(0) == 256, "retirement left a spatial candidate");
    set_extent(A, 50.0f);
    set_extent(B, 40.0f);
    assign({{199, B}});
    check(support(true) == std::vector<std::uint32_t>({B}), "same-address room reload reused stale membership");
    check(spatial.cell({20, 0}).next(0) == 256 && spatial.cell({40, 0}).next(0) == 199,
          "room reload did not index the replacement extent");

    state::Reader restored(saved.out.data(), saved.out.size());
    at1_room_objects_source::state(restored);
    check(support(true) == std::vector<std::uint32_t>({A, C, A}), "checkpoint lost active room objects");
    const auto restored_candidates = spatial.cell({1, 0});
    check(restored_candidates.next(0) == 1 && restored_candidates.next(2) == 135 &&
          restored_candidates.next(136) == 256 && spatial.cell({40, 0}).next(0) == 256,
          "restore must recover both memberships for an aliased collider");

    state::Reader truncated(saved.out.data(), saved.out.size() - 1);
    bool refused = false;
    try { at1_room_objects_source::state(truncated); }
    catch (const std::runtime_error&) { refused = true; }
    check(refused && support(true) == std::vector<std::uint32_t>({A, C, A}),
          "partial checkpoint mutated active room membership");

    // Both near blockers overlap the cell only at fractional coordinates.
    set_extent(A, -20.0f);
    set_extent(B, 3.40f);
    set_extent(C, 3.25f);
    for (const auto room : {A, B, C}) {
        st16(room + 172, 2);
        st32(room + 176, 0x100);
        st32(room + 24, std::bit_cast<std::uint32_t>(4.0f));
        at1_room_geometry::geometry.put(room, at1_room_geometry::load_extent(room + 4));
    }
    st8(0x7ed570 + 40 * 2 + 39, 1);
    assign({{12, A}, {71, A}, {93, B}, {139, C}, {240, A}});
    for (unsigned query : {0x1B1D94, 0x1B1E0C, 0x1B1EA0, 0x1B1F34}) {
        const auto [retail, retail_visits] = interaction_cell(false, query);
        const auto [indexed, indexed_visits] = interaction_cell(true, query, true);
        check(retail == B && retail == indexed && retail_visits == 3 && indexed_visits == 1,
              "cell interaction no longer preserves blocker order or skips distant volumes");
    }
    const auto authored_refill = interaction_cell(false, 0x1B1D94, false, true);
    set_extent(A, -20.0f);
    spatial.changed(A);
    const auto indexed_refill = interaction_cell(true, 0x1B1D94, false, true);
    check(authored_refill.first == A && indexed_refill == authored_refill && !move_on_refill,
          "cell interaction reused candidates across a non-unwinding author event");
    check(ld32(A + 4) == std::bit_cast<std::uint32_t>(-20.0f),
          "the owned volume wrote a duplicate extent into guest RAM");

    at1_room_objects_source::retire_allocation(A);
    check(at1::field::active_room_objects.find(A) == -1, "allocation retirement left script slots at a freed object");
    set_extent(A, 40);
    assign({{12, A}});
    check(spatial.cell({3, 0}).next(0) == 256 && spatial.cell({40, 0}).next(0) == 12,
          "an allocation address retained the previous object's extent");

    for (unsigned entry : {0x1B16A8, 0x1B1730, 0x1B1844}) {
        const auto stock = scripted_volume_query(entry, false);
        const auto indexed = scripted_volume_query(entry, true);
        if (stock.callbacks.size() != 2) {
            throw std::runtime_error("room query " + std::to_string(entry) + " made " +
                                     std::to_string(stock.callbacks.size()) + " source callbacks");
        }
        check(indexed.callbacks == stock.callbacks && indexed.floor == stock.floor,
              "room query changed authored callback order or support writes");
        check(stock.visited == 3 && indexed.visited == 2,
              "a disjoint room volume still entered the authored receiver");
    }
    check_other_owned_predicates();
    check_projectile_volume();
}
