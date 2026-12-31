#pragma once
#include "scene_registry_revision.hpp"

namespace ps2::ram_policy {
inline void written(std::uint32_t at, unsigned bytes) {
    scene_registry_revision::written_ram(at, bytes);
}
} // namespace ps2::ram_policy

#include "ps2/deferred_ram.hpp"

namespace ps2::ram_policy {
inline bool group_ram_writes(std::uint32_t at, std::uint32_t bytes) {
    // Preserve each observation and revision, including deferred device
    // ranges whose overwrite can split a pending projection.
    if (!bytes || deferred_ram::pending.load(std::memory_order_relaxed)) return false;
    constexpr auto shift = ram_write_pages::shift;
    const auto last = (at + bytes - 1) >> shift;
    for (auto page = at >> shift; page <= last; ++page)
        if (ram_write_pages::load(page)) return false;
    return true;
}
inline bool group_ipu_writes() { return true; }
} // namespace ps2::ram_policy

#include "ps2/ee_memory.hpp"

// Standalone CPU fixtures link no runtime archive. Use the same definitions
// inline there. PLAYER emits them once, in the RAM owner's translation unit.
#ifndef AT1_LINKED_RAM
#include "ram_publication.inl"
#endif
