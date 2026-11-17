#pragma once
// Native input transport values only: no SDL, guest addresses, queues or policy.
// Enum ordinals, aggregate field order and defaults are part of the existing ABI.
#include <array>
#include <cstdint>

namespace desktop_input {
enum class SurfaceKind { none, dialogue, menu };
enum class PointerAction { activate, cancel, increment, decrement, position };
struct DragRegion {
    std::uint32_t target{};
    std::array<int,4> bounds{}; // normalized actual presented rectangle
    bool operator==(const DragRegion &) const = default;
};
struct Surface {
    SurfaceKind kind{};
    std::uint64_t generation{}, frame{};
    bool can_advance{}, can_cancel{}, can_adjust{};
    std::uint64_t drag_owner{}; // source owner lifetime, NOT surface generation
    std::array<DragRegion,2> drag_regions{};
};
struct PointerCommand {
    PointerAction action{};
    std::uint64_t generation{}, frame{};
    int x{}, y{}; // normalized fitted viewport, 0..65535, NOT desktop pixels
    std::uint64_t presented_frame{}; // immutable clicked image; frame above stays event clock
    std::uint64_t gesture{};
    std::uint32_t target{};
};
struct PointerResult { bool owned{}; std::uint16_t buttons{}; std::uint64_t generation{}; };
struct HostEnvironment {
    bool published{}, focused{}, external{}, widescreen{};
    std::uint64_t viewport_revision{};
};

} // namespace desktop_input
