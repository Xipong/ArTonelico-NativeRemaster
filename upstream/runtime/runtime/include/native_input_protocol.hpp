#pragma once
// Ar tonelico's modal surfaces and pad response. Pointer transport and
// displayed geometry are shared with the host and renderer.
#include "ps2/pointer_command.hpp"
#include <array>
#include <cstdint>

namespace desktop_input {
enum class SurfaceKind { none, dialogue, menu };
enum class ScenePointer { none, field, battle_commands, battle_targets };
struct Surface {
    SurfaceKind kind{};
    std::uint64_t generation{}, frame{};
    bool can_advance{}, can_cancel{}, can_adjust{};
    std::uint64_t drag_owner{}; // source owner lifetime, NOT surface generation
    std::array<DragRegion,2> drag_regions{};
    PointerSpace space{PointerSpace::source_scene};
    ScenePointer scene_pointer{}; // spatial actions use the displayed scene
    bool can_hover{}; // the live menu owner can focus a hit without activating it
    std::uint32_t equivalent_through{}; // last submitted source with this exact native settings page
};
struct PointerResult { bool owned{}; std::uint16_t buttons{}; std::uint64_t generation{}; };
} // namespace desktop_input
