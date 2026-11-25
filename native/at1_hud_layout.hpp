#pragma once

// Placement shared by the source-authored HUD, authenticated sprite bridge,
// and native captions. Atlas texels and source ownership remain unchanged.
#include "at1_ui_coordinates.hpp"
#include "at1_ui_layout_data.hpp"

namespace at1::hud_layout {
using ui_coordinates::CanvasSpace;
using ui_coordinates::Point;
using ui_coordinates::RectD;
using ui_layout::Anchor;
using ui_layout::Placement;

// Party packets still use the ordered scene path. The pure source adapter's
// old right mapping is retained for callers without an editable native owner.
inline constexpr Placement original_right{Anchor::right,0.0,0.0};

constexpr double anchor_fraction(Anchor anchor) noexcept {
    switch(anchor) {
    case Anchor::left: return 0.0;
    case Anchor::center: return 0.5;
    case Anchor::right: return 1.0;
    }
    return -1.0;
}

struct Transform {
    double sx{},sy{},tx{},ty{};
    bool valid() const noexcept {
        return std::isfinite(sx) && std::isfinite(sy) && std::isfinite(tx) && std::isfinite(ty) &&
            sx>0.0 && sy>0.0;
    }
    Point to_canvas(Point p) const noexcept {return {tx+p.x*sx,ty+p.y*sy};}
    Point to_source(Point p) const noexcept {return {(p.x-tx)/sx,(p.y-ty)/sy};}
    RectD to_canvas(RectD r) const noexcept {
        return {tx+r.left*sx,ty+r.top*sy,tx+r.right*sx,ty+r.bottom*sy};
    }
    RectD source_viewport(const CanvasSpace &space) const noexcept {
        return {-tx/sx,-ty/sy,(space.width-tx)/sx,(space.height-ty)/sy};
    }
};

inline Transform resolve(const CanvasSpace &space,Placement placement) noexcept {
    const auto anchor=anchor_fraction(placement.anchor);
    if(!ui_coordinates::valid(space) || anchor<0.0 ||
       !std::isfinite(placement.offset_x) || !std::isfinite(placement.offset_y))return {};
    // The original 4:3 artwork occupies 1440x1080 logical units. Offsets are
    // applied after that source conversion, so one edit has the same meaning
    // at every window size/DPI. The final scene aperture scales both together.
    using Board=ui_coordinates::source::HudBoard;
    return {Board::scale_x,Board::scale_y,
        (space.width-Board::artwork_width)*anchor+placement.offset_x,placement.offset_y};
}
} // namespace at1::hud_layout
