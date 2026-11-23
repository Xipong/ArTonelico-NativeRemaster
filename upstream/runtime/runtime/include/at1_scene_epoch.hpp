#pragma once

#include <atomic>
#include <cstdint>

namespace ps2::gs::authored_scene {
// Render-owner reset/resize revokes tickets admitted to the preceding layout.
inline std::atomic<std::uint64_t> layout{1};
inline void invalidate_layout() noexcept { layout.fetch_add(1, std::memory_order_release); }
}
