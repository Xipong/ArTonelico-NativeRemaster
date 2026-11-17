#pragma once
#include <cstdint>

namespace desktop_input {
// Client-coordinate viewport supplied by the presentation owner. No SDL, aspect
// policy, guest resolution or render backend is selected by this value helper.
struct ClientViewport { int x{}, y{}, width{}, height{}; };

inline bool normalize_pointer(ClientViewport viewport, int x, int y, int &nx, int &ny) {
    if (viewport.width <= 0 || viewport.height <= 0) return false;
    const auto dx = static_cast<std::int64_t>(x) - viewport.x;
    const auto dy = static_cast<std::int64_t>(y) - viewport.y;
    if (dx < 0 || dy < 0 || dx >= viewport.width || dy >= viewport.height) return false;
    // Preserve the existing half-open 16-bit transport domain and integer floor.
    // Conversion precedes subtraction; even synthetic extreme coordinates are safe.
    nx = static_cast<int>(dx * 65536 / viewport.width);
    ny = static_cast<int>(dy * 65536 / viewport.height);
    return true;
}
} // namespace desktop_input
