#pragma once

#include <cstdint>

namespace at1::vulkan_draw_calls {

// A runtime diagnostic may observe draw calls through the scene painter.
// Standalone users of the painter leave the counter unset.
inline thread_local std::uint64_t *current{};

inline void record() {
    if (current) [[unlikely]] ++*current;
}

} // namespace at1::vulkan_draw_calls
