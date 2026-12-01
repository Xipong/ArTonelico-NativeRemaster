#pragma once
// Initialization bookkeeping for the World field fragment arena. Gather writes
// pack samples densely from lane zero, so a resolve group can only read back
// the prefix its own shapes admitted; every lane beyond that prefix keeps the
// tag that wrote it and is rejected by the shader. Zeroing that prefix once per
// growing high water therefore replaces the fixed full-arena clear with a
// range proportional to the admitted footprint.
#include <cstdint>

namespace ps2::renderer::gpu::hw::field_clear {
struct Range {
    std::uint64_t offset{},bytes{};
    explicit operator bool() const noexcept { return bytes!=0; }
};

// Zeroed prefix of one encoder's arena. Ranges only ever grow, so an earlier
// clear keeps covering every group admitted after it, and a smaller later
// group needs no clear at all because its lanes are already either zero or
// belong to another tag.
class HighWater {
    std::uint64_t cleared_{};
public:
    constexpr HighWater() noexcept=default;
    explicit constexpr HighWater(std::uint64_t cleared) noexcept : cleared_(cleared) {}

    constexpr Range admit(std::uint64_t addressed_bytes) noexcept {
        if (addressed_bytes<=cleared_) return {};
        const Range range{cleared_,addressed_bytes-cleared_};
        cleared_=addressed_bytes;
        return range;
    }

    // A fresh encoder or a tag restart never inherits another cleared prefix.
    constexpr void restart() noexcept { cleared_=0; }
    constexpr std::uint64_t cleared() const noexcept { return cleared_; }
};
}
