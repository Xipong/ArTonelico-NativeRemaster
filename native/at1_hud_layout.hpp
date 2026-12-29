#pragma once

#include "at1_ui_coordinates.hpp"
#include "at1_ui_layout_data.hpp"

namespace at1::hud_layout {
// Party packets are still authored against the right edge.
inline constexpr ui_layout::Placement original_right{ui_layout::Anchor::right, 0.0, 0.0};

inline auto resolve(const ui_coordinates::CanvasSpace &space, ui_layout::Placement placement) noexcept {
    return ps2::hud_geometry::resolve<ui_coordinates::source::width, ui_coordinates::source::height>(space, placement);
}
} // namespace at1::hud_layout
