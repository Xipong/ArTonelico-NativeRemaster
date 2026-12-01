#pragma once

#include <atomic>
#include <cstdint>

namespace ps2::renderer::authored_scene {
// Render-owner reset/resize revokes tickets admitted to the preceding layout.
inline std::atomic<std::uint64_t> layout{1};
// Published by the primary renderer after native scene initialization.
// This is a renderer-lifetime capability, not a promise that a specific
// draw or frame has been admitted, and never depends on a diagnostic sink.
inline std::atomic<bool> wide_geometry_owner{false};
inline void invalidate_layout() noexcept { layout.fetch_add(1, std::memory_order_release); }
}
