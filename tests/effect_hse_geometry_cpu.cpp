#include "at1/hse_geometry.hpp"
#include "at1/effect_trig.hpp"

#include <algorithm>
#include <bit>
#include <cassert>
#include <limits>

#ifdef AT1_HSE_GEOMETRY_AOT
#include "hse_geometry_author.hpp"
#endif

namespace geom = at1::hse_geometry;
namespace hse = at1::hse_source;

static void check(const geom::Vertex &v, int x, int y, unsigned u, unsigned t) {
    assert(v.x16 == x && v.y16 == y && v.u16 == u && v.v16 == t);
}

static void same(const geom::Quad &a, const geom::Quad &b) {
    assert(a.part_offset == b.part_offset && a.image == b.image);
    for (unsigned i = 0; i < a.vertices.size(); ++i)
        check(a.vertices[i], b.vertices[i].x16, b.vertices[i].y16, b.vertices[i].u16, b.vertices[i].v16);
}

struct TrigProbe {
    unsigned calls{}, refuse_at{~0u};
    std::array<std::uint32_t, 255> radians{};

    geom::Trig feed() noexcept {
        return {this, +[](void *context, float radians) noexcept -> std::optional<geom::SinCos> {
            auto &self = *static_cast<TrigProbe *>(context);
            assert(self.calls < self.radians.size());
            self.radians[self.calls] = std::bit_cast<std::uint32_t>(radians);
            if (self.calls++ == self.refuse_at) return {};
            return at1::effect_trig::sample(nullptr, radians);
        }};
    }
};

static hse::Pose repeated_pose() {
    hse::Pose pose{1, 0, 1, 3, -5, {}};
    for (unsigned i = 0; i < 127; ++i)
        pose.parts.push_back({23+28*i, 1, 0, 44, 17, 19, 11, 13, 0, -20, 151, -2048, 3072});
    return pose;
}

static void angle_reuse_and_exact_keys() {
    auto pose = repeated_pose();
    geom::Transform tr{{32768, 31600}, .625f, 1.25f, 17, true, false};
    std::array<geom::Quad, 127> quads{};
    TrigProbe probe;
    assert(geom::build(pose, tr, quads, probe.feed()));
    assert(probe.calls == 1); // actor and all 127 local angles coincide
    for (auto &part : pose.parts) part.rotation = 513;
    probe = {};
    assert(geom::build(pose, tr, quads, probe.feed()));
    assert(probe.calls == 2); // one actor and one mirrored local angle
    const auto mirrored = probe.radians[1];
    tr.flip_x = false;
    probe = {};
    assert(geom::build(pose, tr, quads, probe.feed()));
    assert(probe.calls == 2 && probe.radians[1] != mirrored); // no reuse across builds

    pose.parts.resize(4);
    const auto output = std::span(quads).first(pose.parts.size());
    pose.parts[2].rotation = 0;
    probe = {};
    assert(geom::build(pose, tr, output, probe.feed()));
    assert(probe.calls == 2); // an actor-angle part does not evict the local sample
    pose.parts[1].rotation = 4609;
    pose.parts[2].rotation = 513;
    probe = {};
    assert(geom::build(pose, tr, output, probe.feed()));
    assert(probe.calls == 4); // distinct full-turn inputs keep distinct source rounding
    assert(probe.radians[1] != probe.radians[2] && probe.radians[1] == probe.radians[3]);

    tr.rotation = -4097;
    for (unsigned i = 0; i < pose.parts.size(); ++i) pose.parts[i].rotation = i%2 ? 8192 : 4097;
    probe = {};
    assert(geom::build(pose, tr, output, probe.feed()));
    assert(probe.calls == 0); // source fast paths at combined 0 and positive 4095
    assert(geom::build(pose, tr, output));
    tr.rotation = -4096;
    for (auto &part : pose.parts) part.rotation = 4095;
    probe = {};
    assert(geom::build(pose, tr, output, probe.feed()));
    assert(probe.calls == 2); // negative -1 is rotated, unlike positive 4095

    tr.rotation = 17;
    for (auto &part : pose.parts) part.rotation = 513;
    pose.parts.back().rotation = 514;
    const auto before = quads;
    probe = {};
    probe.refuse_at = 2;
    assert(!geom::build(pose, tr, output, probe.feed()));
    assert(probe.calls == 3); // refusal after repeated angles still publishes nothing
    for (unsigned i = 0; i < quads.size(); ++i) same(quads[i], before[i]);
    pose.parts.back().u = 250;
    probe = {};
    assert(!geom::build(pose, tr, output, probe.feed()));
    assert(probe.calls == 2);
    for (unsigned i = 0; i < quads.size(); ++i) same(quads[i], before[i]);
}

static void independent_part_equivalence() {
    auto pose = repeated_pose();
    constexpr std::array<unsigned, 12> rotations{0, 1, 513, 513, 4094, 4095, 4096, 4097, 32767, 32768, 65534, 65535};
    for (unsigned i = 0; i < pose.parts.size(); ++i) {
        pose.parts[i].rotation = rotations[i%rotations.size()];
        pose.parts[i].flags = i%4;
    }
    std::array<geom::Quad, 127> together{};
    for (const std::int16_t turn : {-32768, -4097, -4096, -1, 0, 1, 4095, 4096, 32767}) {
        for (unsigned flips = 0; flips < 4; ++flips) {
            const geom::Transform tr{{32768, 31600}, .625f, 1.25f, turn, bool(flips&1), bool(flips&2)};
            assert(geom::build(pose, tr, together, at1::effect_trig::source));
            for (unsigned i = 0; i < pose.parts.size(); ++i) {
                const hse::Pose one{pose.cel_count, pose.group, pose.duration, pose.x, pose.y, {pose.parts[i]}};
                std::array<geom::Quad, 1> independent{};
                assert(geom::build(one, tr, independent, at1::effect_trig::source));
                same(together[i], independent.front());
            }
        }
    }
}

static void axis_and_rejection() {
    hse::Pose pose{1, 0, 1, 3, -5, {{23, 1, 0, 44, 239, 0, 17, 11, 4095, -20, 151, -2048, 3072}}};
    const geom::Transform placement{{1000, -1000}, .5f, 1.25f, 0, true, true};
    std::array<geom::Quad, 1> quad{};
    // The last positive step of a turn is the original fast path, no trig.
    assert(geom::build(pose, placement, quad));
    assert(quad[0].part_offset == 23 && quad[0].image == 44);
    check(quad[0].vertices[0], 2104, -1542, 3825, 175);
    check(quad[0].vertices[1], 2040, -1542, 4096, 175);
    check(quad[0].vertices[2], 2104, -1386, 3825, 0);
    check(quad[0].vertices[3], 2040, -1386, 4096, 0);
    assert(geom::origin_2d(320, 224).x16 == 32768 && geom::origin_2d(320, 224).y16 == 32768);
    assert(!geom::build(pose, placement, {}));
    auto invalid = placement;
    invalid.y_scale = 0;
    assert(!geom::build(pose, invalid, quad));
    invalid.y_scale = std::numeric_limits<float>::infinity();
    assert(!geom::build(pose, invalid, quad));
    auto second = pose.parts.front();
    second.offset = 51;
    second.rotation = 1;
    pose.parts.push_back(second);
    std::array<geom::Quad, 2> untouched{};
    untouched[0].part_offset = 123;
    untouched[1].image = 456;
    assert(!geom::build(pose, placement, untouched));
    geom::Trig bad_trig{nullptr, +[](void *, float) noexcept -> std::optional<geom::SinCos> {
        return geom::SinCos{std::numeric_limits<float>::quiet_NaN(), 1};
    }};
    assert(!geom::build(pose, placement, untouched, bad_trig));
    pose.parts.back().u = 240; // invalid last part must not publish the first
    assert(!geom::build(pose, placement, untouched));
    assert(untouched[0].part_offset == 123 && untouched[1].image == 456);
}

#ifdef AT1_HSE_GEOMETRY_AOT
namespace {
using namespace ps2;
using Bytes = std::vector<std::uint8_t>;
constexpr unsigned actor = 0x13000, desc = 0x10000, asset = 0x200000;
constexpr unsigned groups = 0x10080, writer = 0xae0000 - 5696, sink = 0x1800000;
constexpr unsigned stack = 0x1f00000, returned = 0xdeadbeef;

Bytes read(const char *path) {
    std::ifstream f(path, std::ios::binary);
    assert(f);
    return {std::istreambuf_iterator<char>(f), {}};
}

auto trig_sample(void *, float radians) noexcept -> std::optional<geom::SinCos> {
    Cpu c{};
    set32(c.r[29], stack - 0x10000);
    c.budget = 100000;
    const auto call = [&](unsigned entry) {
        set32(c.r[31], returned);
        c.f[12] = std::bit_cast<std::uint32_t>(radians);
        gen::unit_00B2(c, entry, 0);
        assert(c.pc == returned && c.r[29].w[0] == stack - 0x10000);
        return std::bit_cast<float>(c.f[0]);
    };
    return geom::SinCos{call(287), call(278)};
}

unsigned compare(const Bytes &bytes, unsigned cel, const std::array<std::int16_t, 32> &slots,
                 std::int16_t x, std::int16_t y, float sx, float sy, std::int16_t turn,
                 bool flip_x = false, bool flip_y = false, bool direct = false) {
    const auto pose = hse::pose(bytes, cel, slots);
    assert(pose && !pose->parts.empty());
    std::copy(bytes.begin(), bytes.end(), ram.begin() + asset);
    st32(actor + 8, desc);
    st32(desc + 4, asset + 12);
    const unsigned counts = asset + 12 + ((ld16(asset + 8) * 10 + 3) & ~3u);
    st32(desc + 12, counts);
    st32(desc + 16, groups);
    unsigned part = counts + ((ld8(asset + 4) + 3) & ~3u);
    for (unsigned i = 0; i < ld8(asset + 4); ++i) {
        st32(groups + 4*i, part);
        part += 28 * ld8(counts + i);
    }
    for (unsigned i = 0; i < slots.size(); ++i) st16(actor + 52 + 2*i, slots[i]);
    st16(actor + 12, x);
    st16(actor + 14, y);
    st32(actor + 16, 100);
    st32(actor + 116, 0x80808080);
    st16(actor + 124, 0);
    st16(actor + 126, cel);
    st8(actor + 131, 1);
    st16(actor + 132, turn);
    st32(actor + 140, std::bit_cast<std::uint32_t>(sx));
    st32(actor + 144, std::bit_cast<std::uint32_t>(sy));
    st32(actor + 148, (flip_x ? 2 : 0) | (flip_y ? 4 : 0) | (direct ? 16 : 0));
    st32(writer, sink);
    st32(writer + 48, 0);
    gen::draws.clear();
    Cpu c{};
    set32(c.r[4], actor);
    set32(c.r[29], stack);
    set32(c.r[31], returned);
    c.budget = 1000000;
    gen::draw(c, 146, 0);
    assert(c.pc == returned && c.r[29].w[0] == stack && gen::draws.size() == pose->parts.size());

    const geom::Transform transform{direct ? geom::Origin{x,y} : geom::origin_2d(x,y), sx, sy, turn, flip_x, flip_y};
    std::vector<geom::Quad> quads(pose->parts.size());
    assert(geom::build(*pose, transform, quads, {nullptr, trig_sample}));
    unsigned rotated = 0;
    for (unsigned i = 0; i < quads.size(); ++i) {
        const auto [address, is_rotated] = gen::draws[i];
        const auto &quad = quads[i];
        assert(quad.part_offset == pose->parts[i].offset && quad.image == pose->parts[i].image);
        assert(address >= sink && address < sink + 8192);
        auto source_word = [&](unsigned corner, unsigned lane) { return ld32(address + 32*corner + lane); };
        for (unsigned j = 0; j < 4; ++j) {
            // Read the originally authored XYUV words, reconstructing only
            // the two implicit corners of the axis writer. No GIF consumer.
            const auto i_x = is_rotated ? j : j % 2;
            const auto i_y = is_rotated ? j : j / 2;
            check(quad.vertices[j], static_cast<std::int32_t>(source_word(i_x, 64)),
                  static_cast<std::int32_t>(source_word(i_y, 68)), source_word(i_x, 48), source_word(i_y, 52));
        }
        rotated += is_rotated;
    }
    return rotated;
}
} // namespace
#endif

int main(int argc, char **argv) {
    axis_and_rejection();
    angle_reuse_and_exact_keys();
    independent_part_equivalence();
#ifdef AT1_HSE_GEOMETRY_AOT
    assert(argc == 5);
    const auto elf = read(argv[1]);
    assert(elf.size() >= 0x1000 + 9938616);
    std::copy_n(elf.begin() + 0x1000, 9938616, ps2::ram.begin() + 0x100000);
    const auto walk = read(argv[2]), effect = read(argv[3]), slot_bytes = read(argv[4]);
    std::array<std::int16_t, 32> slots{};
    assert(slot_bytes.size() == 2*slots.size());
    for (unsigned i = 0; i < slots.size(); ++i)
        slots[i] = static_cast<std::int16_t>(slot_bytes[2*i] | (unsigned(slot_bytes[2*i+1]) << 8));
    // Draw-time placement from the source wrapper's mode-1 branch, not
    // claimed as a retained live capture of either replay's transform.
    for (unsigned cel = 19; cel <= 22; ++cel)
        assert(compare(walk, cel, slots, 320, 224, .5f, .5f, 0) == 16);
    assert(compare(effect, 31, slots, 320, 224, .5f, .5f, 0) == 0);
    // Controlled non-default owner transforms exercise both mirror branches,
    // signed turn, non-uniform scales, and the already-converted origin.
    assert(compare(walk, 22, slots, 300, 180, 1, 1, 0, true) == 16);
    assert(compare(effect, 31, slots, 32700, 31600, .625f, 1.25f, -213, false, true, true) == 3);
    for (const std::int16_t turn : {-32768, -4097, -4096, -1, 4095, 4096, 32767})
        for (unsigned flips = 0; flips < 4; ++flips)
            compare(walk, 22, slots, 32700, 31600, .625f, 1.25f, turn, bool(flips&1), bool(flips&2), true);
    std::cout << "retail HSE author XYUV: four 19-part cels and one 3-part cel, plus controlled and turn-boundary placements\n";
#else
    (void) argc;
    (void) argv;
#endif
}
