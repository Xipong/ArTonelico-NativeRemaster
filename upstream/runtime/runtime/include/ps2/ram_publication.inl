#pragma once
#include "ram_watches.inl"

namespace ps2::ram_policy {
inline bool observes_copy(std::uint32_t to, std::uint32_t bytes) {
    if (!scene_source::world_write_observer.load(std::memory_order_relaxed)) return false;
    const auto last = (to + bytes - 1) >> ram_write_pages::shift;
    for (auto page = to >> ram_write_pages::shift; page <= last; ++page)
        if (ram_write_pages::load(page) & ram_write_pages::world) return true;
    return false;
}
} // namespace ps2::ram_policy

#ifdef AT1_LINKED_RAM
#define PS2_RAM_FUNCTION
#else
#define PS2_RAM_FUNCTION inline
#endif
#include "ps2/deferred_transfers.inl"
#undef PS2_RAM_FUNCTION
