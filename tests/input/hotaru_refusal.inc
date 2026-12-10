// Reuses the field movement oracle's retail sweep, actor ABI and RAM image.
#include "at1_event_script.hpp"
#include "at1_event_vm.hpp"
#include "ps2/disc.hpp"

namespace {
std::vector<std::uint8_t> payload;
Position landing;
constexpr unsigned Context = 0x12b0000, EventBytes = 0x12c0000, Lines = 0x12d0000;

void load_q01(std::istream& grid) {
    const unsigned width = grid.get(), depth = grid.get();
    st32(Map, 1 | (width << 16) | (depth << 24));
    st32(Map + 12, Cells);
    unsigned record = Cells + width * depth * 8;
    for (unsigned cell = 0; cell < width * depth; ++cell) {
        const unsigned count = grid.get(), header = Cells + cell * 8;
        st8(header, count);
        st32(header + 4, record);
        for (unsigned i = 0; i < count; ++i) {
            const unsigned shape = grid.get(), category = grid.get();
            st8(record++, shape | (category << 5));
            st8(record++, grid.get());
            st8(record++, grid.get());
        }
    }
    if (!grid) throw std::runtime_error("truncated Q01 grid");
}

void try_exits(Position start_position, bool inside_pillar) {
    bool reached_street = false;
    for (int dx : {-1, 0, 1}) for (int dz : {-1, 0, 1}) {
        if (!dx && !dz) continue;
        write_position(Actor + 96, start_position);
        write_float(Actor + 1556, start_position.y);
        write_float(Actor + 1560, start_position.y);
        write_float(Actor + 1564, 0.f);
        write_float(Extra, -1.f);
        // First push toward the pillar, then try each direction from there.
        for (int step = -15; step < 120; ++step) {
            auto next = read_position(Actor + 96);
            next.x += step < 0 ? -5 : dx * 5;
            if (step >= 0) next.z += dz * 5;
            write_position(Proposed, next);
            auto move = start(false);
            original::movement(move, 0x1a3b4c);
        }
        const auto end = read_position(Actor + 96);
        if (inside_pillar && (int(end.x / kCellSize) != 26 || int(end.z / kCellSize) != 23))
            throw std::runtime_error("stock approach escaped the closed gear pillar");
        reached_street |= std::hypot(end.x - start_position.x, end.z - start_position.z) > 3 * kCellSize;
    }
    if (!inside_pillar && !reached_street) throw std::runtime_error("cannot walk from stair back to street");
}
}

std::uint64_t ps2::disc::mount_revision() { return 1; }
ps2::disc::AssetBytes ps2::disc::named_resource(std::string_view name, std::size_t) {
    if (name != "Event/433.evd") throw std::runtime_error("unexpected event");
    return std::make_shared<const std::vector<std::uint8_t>>(payload);
}
void ps2::at1_event_vm::publish_labels(std::uint32_t, const ::at1::event::LabelIndex&) {
    throw std::runtime_error("unexpected label publication");
}

// Observe the real tween initializer's destination, speed and arc.
void tween(Cpu& c) {
    if (std::bit_cast<float>(c.f[12]) != 7.5f || std::bit_cast<float>(c.f[14]) != 0.5f)
        throw std::runtime_error("refusal jump animation changed");
    landing = read_position(c.r[6].w[0]);
    c.pc = c.r[31].w[0];
}

void refusal(char** argv) {
    std::ifstream file(argv[2], std::ios::binary), grid(argv[3], std::ios::binary);
    payload.assign(std::istreambuf_iterator<char>(file), {});
    load_q01(grid);
    st32(0xd11e20, Actor);
    // Lyner's height and collision radius from 0x1b4050 and 0x1c0d0c.
    st16(Actor + 14, static_cast<unsigned>(read_float(0x829660) / kHeightUnit));
    st32(Actor + 24, ld32(0xa78a58));
    for (bool fixed : {false, true}) {
        Cpu event = start(false);
        set32(event.r[4], 433);
        set32(event.r[16], EventBytes);
        set32(event.r[18], Context);
        st32(Context + 4, Lines);
        if (!ps2::at1_event::load(event)) throw std::runtime_error("EVD433 publication failed");
        if (!fixed) copy_to_ram(EventBytes, payload.data(), payload.size());
        const auto stream = ld32(Context + 8);
        for (const Position origin : {Position{27.46f, 0, 22.43f}, Position{27.46f, -0.5f, 22.43f},
                                      Position{27.46f, -2, 22.43f}, Position{27.94f, -2, 22.43f}}) {
            write_position(Actor + 96, {origin.x * kCellSize, origin.y * kHeightUnit, origin.z * kCellSize, 1});
            set32(event.r[19], stream);
            set32(event.r[20], 4);
            original::event(event, 0x1920bc); // skip staged starting coordinates
            if (event.r[16].w[0] != 26) throw std::runtime_error("refusal did not use live player position");
            set32(event.r[20], 43);
            original::event(event, 0x192e34); // authored vector
            set32(event.r[20], 47);
            const auto opcode = ld32(stream + 47 * 4);
            if (opcode != (fixed ? 0x7ffff0b1u : 0x7ffff0acu)) throw std::runtime_error("unexpected move");
            original::event(event, fixed ? 0x193c88 : 0x193a84);
            const Position expected = fixed ? Position{27.5f * kCellSize, -4 * kHeightUnit, 23.5f * kCellSize}
                : Position{(origin.x - 0.5f) * kCellSize, (origin.y - 2) * kHeightUnit, (origin.z + 1.5f) * kCellSize};
            if (!near(expected.x, landing.x) || !near(expected.y, landing.y) || !near(expected.z, landing.z))
                throw std::runtime_error("unexpected landing");
            try_exits(landing, !fixed && origin.y > -1);
        }
    }
}
