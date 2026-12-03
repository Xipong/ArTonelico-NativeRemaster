#pragma once

#include "at1_field_movement.hpp"

namespace at1::field_grid {

struct Bounds {
    float left, near, right, far;

    [[nodiscard]] Footprint contour() const {
        return {{{{left, near}, {left, far}, {right, far}, {right, near}}}, 4};
    }
};

struct RoomVolume {
    Bounds cells;
    float bottom_step, top_step;
    unsigned mode;
    std::uint32_t flags;

    [[nodiscard]] bool enabled() const { return (flags & 0x300u) == 0x300u; }
    [[nodiscard]] bool walkable_surface() const { return flags & 0xc00u; }

    [[nodiscard]] Bounds world_bounds() const {
        return {source_cell_axis(cells.left), source_cell_axis(cells.near),
                source_cell_axis(cells.right), source_cell_axis(cells.far)};
    }

    [[nodiscard]] bool covers(CellIndex cell, int lower, int upper) const {
        return enabled() && cells.left <= cell.x && cell.x < cells.right &&
               cells.near <= cell.z && cell.z < cells.far && lower < top_step && bottom_step < upper;
    }
};

struct NpcVolume {
    Position position;
    Point authored_center;
    int height_steps;
    std::uint32_t flags;

    [[nodiscard]] Bounds world_bounds() const {
        const auto center = flags & 0xeu ? authored_center : position.horizontal();
        const auto x = source_cell_axis(float(support_detail::cell_axis(center.x)));
        const auto z = source_cell_axis(float(support_detail::cell_axis(center.z)));
        const auto extension = flags & 0xeu ? (flags >> 8u) & 15u : 0u;
        return {extension == 4 ? x-kCellSize : x, extension == 2 ? z-kCellSize : z,
                (extension == 8 ? x+kCellSize : x)+kCellSize, (extension == 6 ? z+kCellSize : z)+kCellSize};
    }
};

[[nodiscard]] inline float body_top(const ActorMovement& actor, const Position& position) {
    return contact_math::ee_add(position.y, source_height_step(float(actor.height_steps)));
}

[[nodiscard]] inline bool npc_volume_active(
        const CollisionField* field, const ActorMovement& actor, const Position& candidate, const NpcVolume& npc) {
    if (npc.position.y < body_top(actor, candidate)) return false;
    const auto top = npc.position.y + source_height_step(float(npc.height_steps));
    if (candidate.y >= top) return true;

    const auto* cell = field ? field->cell(support_detail::cell_axis(npc.position.x),
                                         support_detail::cell_axis(npc.position.z)) : nullptr;
    if (!cell || !cell->valid) return false;
    const int lower = truncate_height_band(fractional_height_band(top - npc.position.y, 0.0f));
    const int upper = truncate_height_band(fractional_height_band(candidate.y - npc.position.y, 0.0f));
    return !field->obstructed(*cell, lower, upper);
}

[[nodiscard]] inline bool room_volume_active(
        const ActorMovement& actor, const Position& candidate, const RoomVolume& room) {
    if (!room.enabled()) return false;
    const auto top = body_top(actor, candidate);
    const auto bottom = source_height_step(room.bottom_step);
    if (!room.mode && room.top_step - fractional_height_band(actor.far_ground) > 8.0f && top < bottom) return true;
    if (room.mode > 1) return true;
    if (bottom <= top) return false;
    return room.mode || source_height_step(room.top_step) < candidate.y;
}

[[nodiscard]] inline float room_support(const ActorMovement& actor, const RoomVolume& room, float incumbent) {
    if (!room.enabled() || !room.walkable_surface()) return incumbent;
    const auto height = source_height_step(room.top_step);
    if (height < actor.position.y - kHeightUnit || incumbent <= height) return incumbent;
    if (disk_overlaps(room.world_bounds().contour(), {}, actor.position.horizontal(), actor.radius)) return height;
    return incumbent;
}

[[nodiscard]] inline std::optional<CornerContact> nearest_edge(
        const Footprint& contour, Point point, float radius, bool& corner_possible) {
    const Position p{point.x, 0.0f, point.z};
    for (unsigned i = 0; i < contour.count; ++i) {
        const auto edge = project_edge(p, world_vertex({}, contour.vertices[i]),
            world_vertex({}, contour.vertices[(i + 1) % contour.count]), radius);
        corner_possible |= edge.touches;
        const auto distance = contact_length(edge.displacement);
        if (distance <= radius) return CornerContact{edge.displacement, distance};
    }
    return std::nullopt;
}

inline bool resolve_npc_contact(const CollisionField* field, const ActorMovement& actor,
                                const NpcVolume& npc, Position& candidate) {
    if (!npc_volume_active(field, actor, candidate, npc)) return false;
    const auto contour = npc.world_bounds().contour();
    bool may_touch_corner = false;
    auto contact = nearest_edge(contour, candidate.horizontal(), actor.radius, may_touch_corner);
    if (!contact && may_touch_corner) {
        const auto corner = nearest_corner(contour, {}, candidate.horizontal());
        if (corner.distance <= actor.radius) contact = corner;
    }
    if (!contact) return false;
    retract_from_contact(candidate, contact->displacement, contact->distance, actor.radius);
    return true;
}

template<class Step>
bool resolve_room_contact(const ActorMovement& actor, const RoomVolume& room, Position& candidate,
                          bool prior_room_correction, Step&& step) {
    if (!room.enabled()) return false;
    const auto bottom = source_height_step(room.bottom_step), top = source_height_step(room.top_step);
    const auto head = body_top(actor, candidate);
    bool force_wall = room.mode == 1;
    if (!room.mode) {
        force_wall = room.top_step - float(height_band(actor.near_ground)) > 8.0f && head < bottom;
        if (!force_wall && (bottom <= head || candidate.y <= top)) return false;
    } else if (room.mode == 1 && bottom <= head) {
        return false;
    }

    const auto contour = room.world_bounds().contour();
    bool may_touch_corner = false;
    const auto contact = nearest_edge(contour, candidate.horizontal(), actor.radius, may_touch_corner);
    if (contact) {
        if (!force_wall && step(top, false)) return false;
        retract_from_contact(candidate, contact->displacement, contact->distance, actor.radius);
        return true;
    }
    // At most one room object can supply a corner correction per pass.
    // Edge corrections still apply to subsequent objects.
    if (!may_touch_corner || prior_room_correction) return false;
    const auto corner = nearest_corner(contour, {}, candidate.horizontal());
    if (actor.radius < corner.distance) return false;
    retract_from_contact(candidate, corner.displacement, corner.distance, actor.radius);
    return true;
}

} // namespace at1::field_grid
