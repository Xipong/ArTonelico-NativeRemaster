#pragma once
#include "scene_registry_revision.hpp"

namespace ps2::ram_policy {
inline void written(std::uint32_t at, unsigned bytes) {
    scene_registry_revision::written_ram(at, bytes);
}
} // namespace ps2::ram_policy

#include "ps2/deferred_ram.hpp"

namespace ps2::ram_policy {
inline bool observes_stores(std::uint32_t at, std::uint32_t bytes) {
    return any_write_page<ram_write_pages::shift>(at, bytes, ram_write_pages::load);
}
} // namespace ps2::ram_policy

#include "ps2/ee_memory.hpp"

// Standalone CPU fixtures link no runtime archive. Use the same definitions
// inline there. PLAYER emits them once, in the RAM owner's translation unit.
#ifndef AT1_LINKED_RAM
#include "ram_publication.inl"
#endif
