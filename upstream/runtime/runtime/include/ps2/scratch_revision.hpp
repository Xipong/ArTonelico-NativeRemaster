#pragma once
// EE-owner-only provenance for native commands built in the 16 KiB scratchpad.
// These counters are host-only, never serialized. Render must receive owned
// command data at DMA copy time, not access this tracker or guest pointers.
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace ps2::scratch_revision {
inline constexpr unsigned size = 16u << 10;
// Optional EE-owned deferred scratch data. The observer can materialize
// logical bytes before a raw read or overwrite. Keep it unset until the
// transport owns every refusal and serialization path.
using BeforeAccess = void (*)(unsigned,std::size_t) noexcept;
struct AccessOwner { const std::uint8_t *base; BeforeAccess read,write; };
inline std::atomic<const AccessOwner *> access_owner{};
inline void before_access(unsigned offset,std::size_t bytes) noexcept {
    if (const auto owner=access_owner.load(std::memory_order_acquire)) owner->read(offset,bytes);
}
inline void before_access(const std::uint8_t *base,unsigned offset,std::size_t bytes) noexcept {
    if (const auto owner=access_owner.load(std::memory_order_acquire); owner && owner->base==base)
        owner->read(offset,bytes);
}
inline void before_overwrite(unsigned offset,std::size_t bytes) noexcept {
    if (const auto owner=access_owner.load(std::memory_order_acquire)) owner->write(offset,bytes);
}
struct Snapshot {
    unsigned offset = 0;
    std::uint64_t epoch = 0;
    std::array<std::uint64_t, 5> revisions{};
};
// The two halves of a REGLIST quadword can be written at different times.
// A HUD XYZ witness owns its 64-bit lane; the later UV in the other half must
// not revoke it. Existing whole-packet captions keep their quadword snapshots.
struct LaneSnapshot {
    unsigned offset = 0;
    std::uint64_t epoch = 0, revision = 0;
};
namespace detail {
inline std::array<std::uint64_t, size / 16> revisions{};
inline std::array<std::uint64_t, size / 8> lane_revisions{};
inline std::uint64_t epoch = 1;
inline bool exhausted = false;
}
// Never recycle a version. Saturation permanently disables provenance instead
// of risking an ABA match after wrap. Original guest stores remain unaffected.
inline void invalidate() noexcept {
    if (detail::epoch == std::numeric_limits<std::uint64_t>::max()) {
        detail::exhausted = true;
    } else {
        ++detail::epoch;
    }
}
// The deferred owner uses this only after it materializes the logical bytes.
inline void physical_write(unsigned offset, unsigned bytes) noexcept {
    if (!bytes || detail::exhausted) return;
    if (offset >= size || bytes > size - offset) {
        invalidate(); // invalid/wrapping ranges cannot retain any pending claim
        return;
    }
    const unsigned first = offset / 16, last = (offset + bytes - 1) / 16;
    for (unsigned q = first; q <= last; ++q) {
        auto &revision = detail::revisions[q];
        if (revision == std::numeric_limits<std::uint64_t>::max()) {
            detail::exhausted = true;
            invalidate();
            return;
        }
        ++revision;
    }
    for (unsigned lane = offset/8; lane <= (offset+bytes-1)/8; ++lane) {
        auto &revision = detail::lane_revisions[lane];
        if (revision == std::numeric_limits<std::uint64_t>::max()) {
            detail::exhausted = true; invalidate(); return;
        }
        ++revision;
    }
}
inline void written(unsigned offset,unsigned bytes) noexcept {
    before_overwrite(offset,bytes);
    physical_write(offset,bytes);
}
inline LaneSnapshot snapshot64(unsigned offset) noexcept {
    if (detail::exhausted || (offset&7u) || offset>size-8) return {};
    return {offset,detail::epoch,detail::lane_revisions[offset/8]};
}
inline bool matches64(const LaneSnapshot &s) noexcept {
    return !detail::exhausted && s.epoch && s.epoch==detail::epoch && !(s.offset&7u) &&
        s.offset<=size-8 && s.revision==detail::lane_revisions[s.offset/8];
}
inline Snapshot snapshot80(unsigned offset) noexcept {
    Snapshot result{};
    if (detail::exhausted || (offset & 15u) || offset > size - 80) return result;
    result.offset = offset;
    result.epoch = detail::epoch;
    for (unsigned q = 0; q < 5; ++q) result.revisions[q] = detail::revisions[offset / 16 + q];
    return result;
}
inline bool matches(const Snapshot &snapshot) noexcept {
    if (detail::exhausted || !snapshot.epoch || snapshot.epoch != detail::epoch ||
        (snapshot.offset & 15u) || snapshot.offset > size - 80) return false;
    for (unsigned q = 0; q < 5; ++q)
        if (snapshot.revisions[q] != detail::revisions[snapshot.offset / 16 + q]) return false;
    return true;
}
}
