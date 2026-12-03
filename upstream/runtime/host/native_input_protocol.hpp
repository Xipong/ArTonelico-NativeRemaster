#pragma once
// Native input transport values only: no SDL, guest addresses, queues or policy.
// Host and native consumers share this value protocol and are rebuilt together.
#include <array>
#include <cstdint>
#include <memory>
#include "../runtime/include/native_input_geometry.hpp"

namespace desktop_input {
enum class SurfaceKind { none, dialogue, menu };
enum class PointerSpace { source_scene, native_canvas };
enum class ScenePointer { none, field, battle_commands, battle_targets };
enum class PointerAction { activate, cancel, increment, decrement, position, finish };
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
    PointerSpace space{PointerSpace::source_scene};
    ScenePointer scene_pointer{}; // spatial actions use the displayed scene
    std::uint64_t geometry_serial{}, geometry_image{}; // receipt owned by PointerBridge, not this value ABI
    bool can_finish{}; // only the displayed PC settings panel
};
struct PointerCommand {
    PointerAction action{};
    std::uint64_t generation{}, frame{};
    int x{}, y{}; // normalized surface space, 0..65535, NOT desktop pixels
    std::uint64_t presented_frame{}; // immutable clicked image; frame above stays event clock
    std::uint64_t gesture{};
    std::uint32_t target{};
    std::uint64_t world_left_frame{}; // left original of a mixed picture, if any
};
struct PointerResult { bool owned{}; std::uint16_t buttons{}; std::uint64_t generation{}; };
struct HostEnvironment {
    bool published{}, focused{}, widescreen{};
    std::uint64_t viewport_revision{};
    // One host publication captures both SDL event units and drawable pixels.
    int client_width{}, client_height{}, drawable_width{}, drawable_height{};
};

// Host action-queue envelope. PointerCommand remains the unchanged source
// consumer ABI; the envelope carries the lease needed across deferred dispatch.
struct PointerDispatch {
    PointerCommand command{};
    std::uint64_t epoch{}, viewport_revision{}, drag_owner{};
    bool widescreen{};
    std::array<DragRegion,2> drag_regions{};
    PointerSpace space{PointerSpace::source_scene};
};

} // namespace desktop_input
