#pragma once
#include "ram_watches.inl"

namespace ps2::ram_policy {
inline bool observes_copy(std::uint32_t to, std::uint32_t bytes) {
    if (!scene_source::world_write_observer.load(std::memory_order_relaxed)) return false;
    return any_write_page<ram_write_pages::shift>(to, bytes, [](unsigned page) {
        return ram_write_pages::load(page) & ram_write_pages::world;
    });
}
} // namespace ps2::ram_policy

#ifdef AT1_LINKED_RAM
#define PS2_RAM_FUNCTION
#else
#define PS2_RAM_FUNCTION inline
#endif
#include "ps2/deferred_transfers.inl"
#undef PS2_RAM_FUNCTION
