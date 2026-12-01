#pragma once
// How much of the shared World field sample arena one encoder has to zero
// before a gather may address it.
//
// The field gather packs every admitted shape densely from lane zero of one
// arena and stores its group tag next to each sample. A resolve accepts a lane
// only when both its tag matches and its depth compares, so a lane that still
// holds zero, or a sample of any other tag, is rejected exactly like a lane
// this group never wrote. Only two events make a stale lane addressable again:
//
//   * a new encoder, whose arena contents were left by an earlier submission;
//   * a tag wrap, after which a group receives a tag that was already used.
//
// `Prefix` therefore records the contiguous prefix one encoder has already
// zeroed. Every gather admits its own footprint and receives only the growth
// beyond that prefix, so an encoder zeroes its largest admitted range once
// instead of rewriting the whole arena before each group.
#include <cstdint>

namespace ps2::renderer::gpu::hw::field_clear {

// The arena holds 4 M field samples of two words each.
inline constexpr std::uint64_t arena_bytes = 32u << 20;
// One clear workgroup stores 16 bytes per invocation for 128 invocations.
inline constexpr std::uint64_t group_bytes = 128 * 16;
static_assert(arena_bytes % group_bytes == 0);

// A tagged group is the first one an encoder may hand out.
inline constexpr unsigned first_tag = 2;

struct Range {
    std::uint64_t offset{};
    std::uint64_t bytes{};
    explicit operator bool() const { return bytes != 0; }
};

class Prefix {
public:
    std::uint64_t cleared() const noexcept { return cleared_; }
    // A fresh encoder inherits no prefix. A tag wrap spends it.
    void restart() noexcept { cleared_ = 0; }

    // The range this encoder still has to zero before a gather addresses
    // `needed` bytes of samples, or nothing when the prefix already covers it.
    // Admitting the same or a smaller footprint later emits no work.
    Range admit(std::uint64_t needed) noexcept {
        if (needed > arena_bytes) needed = arena_bytes;
        if (needed <= cleared_) return {};
        const auto end = span(needed);
        const Range range{cleared_, end - cleared_};
        cleared_ = end;
        return range;
    }

private:
    // Whole clear workgroups only, grown in powers of two: a run of growing
    // groups emits O(log n) ranges and never more than twice the bytes its
    // largest group addresses. `arena_bytes` is a power of two, so the prefix
    // always ends on the arena boundary or earlier.
    static std::uint64_t span(std::uint64_t needed) noexcept {
        std::uint64_t power = group_bytes;
        while (power < needed) power <<= 1;
        return power;
    }

    std::uint64_t cleared_{};
};

}  // namespace ps2::renderer::gpu::hw::field_clear
