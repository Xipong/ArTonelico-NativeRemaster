// The ordered World field path gathers every admitted group into one shared
// sample arena and resolves it with the emit tag stored beside each lane. A
// lane whose tag differs answers exactly like a zeroed lane, so an encoder only
// has to zero what it makes addressable. This fixture replays that contract on
// the real plan: dense addresses from lane zero, a gather that may leave holes
// inside a group's own range, and a resolve that rejects every foreign tag.
#include "field_clear_prefix.hpp"
#include <cstdint>
#include <iostream>
#include <limits>
#include <vector>

namespace {
using ps2::renderer::gpu::hw::field_clear::Prefix;
constexpr std::uint64_t lane_bytes = 8;
constexpr std::uint32_t lane_count = static_cast<std::uint32_t>(
    ps2::renderer::gpu::hw::field_clear::arena_bytes / lane_bytes);
constexpr unsigned first_tag = ps2::renderer::gpu::hw::field_clear::first_tag;
constexpr std::uint32_t unwritten = std::numeric_limits<std::uint32_t>::max();

struct Sample {
    std::uint32_t payload{};
    std::uint32_t tag{};
};

// One ordered group: the address range it resolves, the prefix of that range
// its gather actually rasterized, and the one lane a triangle hole leaves.
struct Group {
    std::uint32_t used{};
    std::uint32_t written{};
    std::uint32_t hole = unwritten;
    std::uint32_t payload{};
};

class Arena {
public:
    explicit Arena(bool plan, bool spend_wrap)
        : plan_(plan), spend_wrap_(spend_wrap), lanes_(lane_count) {}
    // Returns the group's resolved payloads; everything a foreign tag or a
    // zeroed lane answers is reported as zero.
    std::vector<std::uint32_t> run(const Group &group) {
        const auto tag = next_ > 255u ? first_tag : next_;
        if (tag == first_tag && plan_ && spend_wrap_) prefix_.restart();
        if (plan_) {
            const auto range = prefix_.admit(std::uint64_t(group.used) * lane_bytes);
            if (range) { ++clears_; cleared_ += range.bytes; zero(range); }
        } else {
            ++clears_;
            cleared_ += std::uint64_t(group.used) * lane_bytes;
            zero({0, std::uint64_t(group.used) * lane_bytes});
        }
        for (std::uint32_t i = 0; i < group.written; ++i)
            if (i != group.hole) lanes_[i] = Sample{group.payload, tag};
        std::vector<std::uint32_t> out(group.used);
        for (std::uint32_t i = 0; i < group.used; ++i)
            out[i] = lanes_[i].tag == tag ? lanes_[i].payload : 0u;
        next_ = tag + 1;
        return out;
    }
    std::uint64_t cleared() const { return cleared_; }
    unsigned clears() const { return clears_; }
    std::uint64_t prefix() const { return prefix_.cleared(); }

private:
    void zero(const ps2::renderer::gpu::hw::field_clear::Range &range) {
        const auto first = static_cast<std::size_t>(range.offset / lane_bytes);
        const auto last = static_cast<std::size_t>((range.offset + range.bytes) / lane_bytes);
        for (auto i = first; i < last; ++i) lanes_[i] = Sample{};
    }
    bool plan_, spend_wrap_;
    std::vector<Sample> lanes_;
    Prefix prefix_;
    unsigned next_ = first_tag;
    std::uint64_t cleared_{};
    unsigned clears_{};
};

std::vector<Group> wrap_sequence() {
    // A wide tagged group seeds a sample under tag 2. Plain clipped groups
    // advance the tag to its last value without touching that lane. The wrap
    // then hands tag 2 out again to a narrow group that leaves lane 500 a
    // triangle hole: exactly the lane the stale seed still occupies.
    std::vector<Group> groups{Group{65536, 65536, unwritten, 0x8000aaaau}};
    for (unsigned i = 0; i < 253; ++i) groups.push_back(Group{10000, 0, unwritten, 0x40000000u + i});
    groups.push_back(Group{10000, 10000, 500, 0x8000bbbbu});
    return groups;
}

unsigned failures;
void expect(bool ok, const char *what) {
    if (ok) return;
    std::cout << "FAILED: " << what << '\n';
    ++failures;
}

void check_prefix() {
    Prefix prefix;
    const auto group = ps2::renderer::gpu::hw::field_clear::group_bytes;
    expect(!prefix.admit(0), "empty admit emitted work");
    const auto first = prefix.admit(group);
    expect(first.offset == 0 && first.bytes == group && prefix.cleared() == group,
           "first admit is not one aligned group");
    expect(!prefix.admit(group), "repeated admit emitted work");
    expect(!prefix.admit(group / 2), "smaller admit emitted work");
    std::uint64_t previous = prefix.cleared();
    for (std::uint64_t asked = group + 1; asked < (1u << 20); asked = asked * 3 / 2) {
        const auto range = prefix.admit(asked);
        if (range) {
            expect(range.offset == previous, "growth admit is not contiguous");
            expect(!(range.bytes & (range.bytes - 1)), "growth admit is not a power of two");
            expect(range.bytes % group == 0, "growth admit is not a whole workgroup");
            expect(prefix.cleared() >= asked && prefix.cleared() < 2 * asked,
                   "growth admit is not within twice the asked range");
        }
        previous = prefix.cleared();
        expect(!prefix.admit(asked), "settled admit emitted work");
    }
    prefix.restart();
    expect(!prefix.cleared(), "restart kept a prefix");
    const auto again = prefix.admit(group * 4);
    expect(!again.offset && again.bytes == group * 4, "restart did not re-clear");
    prefix.restart();
    const auto clamped = prefix.admit(ps2::renderer::gpu::hw::field_clear::arena_bytes + group);
    expect(clamped.bytes == ps2::renderer::gpu::hw::field_clear::arena_bytes &&
               prefix.cleared() == clamped.bytes, "admit past the arena did not clamp");
    if (!failures) std::cout << "prefix admits are contiguous, aligned and bounded\n";
}

void check_wrap_sequence() {
    const auto groups = wrap_sequence();
    Arena reference(false, false), planned(true, true), unspent(true, false);
    std::vector<std::uint32_t> expected, planned_out, unspent_out;
    for (const auto &group : groups) {
        expected = reference.run(group);
        planned_out = planned.run(group);
        unspent_out = unspent.run(group);
        expect(expected == planned_out, "planned clear changed a resolved payload");
        expect(expected.size() == planned_out.size(), "planned clear changed the resolve extent");
    }
    // Every group owned a wide range, so the plan zeroes the largest one once
    // and then re-zeroes only after the wrap.
    expect(planned.clears() == 2u, "planned wrap did not clear exactly twice");
    expect(planned.cleared() < ps2::renderer::gpu::hw::field_clear::arena_bytes,
           "planned clear re-zeroed the whole arena");
    expect(planned.cleared() <= 2 * std::uint64_t(groups.front().used) * lane_bytes + lane_bytes * 4096,
           "planned clear did not stop at the widest admitted range");
    expect(planned.prefix() >= std::uint64_t(groups.back().used) * lane_bytes,
           "planned prefix does not cover the final group");
    // Spending the prefix on a wrap is load bearing: the seed lane keeps tag 2,
    // so a narrow wrapped group with a hole there accepts a stale payload.
    expect(unspent_out != expected, "a wrap that kept its prefix still resolved exactly");
    const auto stale = unspent_out.at(500);
    expect(stale == 0x8000aaaau, "the seeded lane did not survive without a wrap restart");
    expect(expected.at(500) == 0, "the reference did not reject the seeded lane");
    bool exact = true;
    for (std::uint32_t i = 0; i < planned_out.size(); ++i) {
        const bool gathered = i < groups.back().written && i != groups.back().hole;
        if (planned_out[i] != (gathered ? groups.back().payload : 0u)) { exact = false; break; }
    }
    expect(exact, "wrapped group resolved a lane it did not gather");
    if (!failures) std::cout << "tag wrap spends the arena prefix and keeps every resolved lane exact\n";
}
} // namespace

int main() {
    check_prefix();
    check_wrap_sequence();
    if (failures) return 1;
    std::cout << "field arena prefix plan is exact\n";
    return 0;
}
