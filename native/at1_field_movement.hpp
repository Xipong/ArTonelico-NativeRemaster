#pragma once

#include "at1_field_support.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <optional>
#include <span>

namespace at1::field_grid {

struct Position {
    float x{}, y{}, z{}, w{1.0f};

    [[nodiscard]] Point horizontal() const { return {x, z}; }
};

struct ActorMovement {
    Position position;
    float radius, near_ground, far_ground, vertical_speed;
    int height_steps;
    bool ignore_support;
};

struct CellIndex {
    int x, z;
    bool operator==(const CellIndex&) const = default;
};

struct CandidateCells {
    std::array<CellIndex, 9> order;
    unsigned size;
};

inline constexpr float kStepClearance = std::bit_cast<float>(0x41538853u);
inline constexpr float kJumpThreshold = std::bit_cast<float>(0x423241bau);
inline constexpr float kContactOffset = 0.01f;
inline constexpr unsigned kEmptyShape = 21;
using ClipRules = std::array<std::array<std::uint8_t, kEmptyShape>, kEmptyShape>;

namespace movement_detail {

[[nodiscard]] inline bool upper_cell_half(float position, int cell) {
    return position > source_cell_axis(float(cell) + 0.5f);
}

[[nodiscard]] inline bool cell_in_margin(int x, int z) {
    // The map dimensions are bytes. Saturated coordinates can only be outside.
    return x >= -1 && x <= 256 && z >= -1 && z <= 256;
}

[[nodiscard]] inline CandidateCells ordered_cells(int x, int z, bool east, bool south,
                                                  bool all_neighbors) {
    const int sx = east ? 1 : -1;
    const int sz = south ? 1 : -1;
    return {{{{x,z}, {x+sx,z+sz}, {x+sx,z}, {x,z+sz}, {x-sx,z-sz},
              {x-sx,z+sz}, {x+sx,z-sz}, {x-sx,z}, {x,z-sz}}}, all_neighbors ? 9u : 4u};
}

} // namespace movement_detail

[[nodiscard]] inline CandidateCells cells_for_position(Point position, bool all_neighbors) {
    using namespace movement_detail;
    const int x = support_detail::cell_axis(position.x), z = support_detail::cell_axis(position.z);
    if (!cell_in_margin(x, z)) return {{}, 0};
    return ordered_cells(x, z, upper_cell_half(position.x, x), upper_cell_half(position.z, z), all_neighbors);
}

[[nodiscard]] inline CandidateCells cells_for_sweep(Point from, Point destination) {
    using namespace movement_detail;
    const int x = support_detail::cell_axis(destination.x), z = support_detail::cell_axis(destination.z);
    if (!cell_in_margin(x, z)) return {{}, 0};
    const bool east = upper_cell_half(destination.x, x), south = upper_cell_half(destination.z, z);
    // Reuse the destination's EE cell probes. Only the starting halves are
    // needed to choose between the four-cell and nine-cell authored orders.
    const bool changed_side = east != upper_cell_half(from.x, support_detail::cell_axis(from.x)) ||
                              south != upper_cell_half(from.z, support_detail::cell_axis(from.z));
    return ordered_cells(x, z, east, south, changed_side);
}

namespace contact_math {
namespace fp = ps2::fp;
inline std::uint32_t bits(float value) { return std::bit_cast<std::uint32_t>(value); }
inline float real(std::uint32_t value) { return std::bit_cast<float>(value); }
inline float add(float a, float b) { return real(fp::add(bits(a), bits(b))); }
inline float subtract(float a, float b) { return real(fp::sub(bits(a), bits(b))); }
inline float multiply(float a, float b) { return real(fp::mul(bits(a), bits(b))); }
inline float ee_add(float a, float b) {
    std::uint32_t status = 0;
    return real(fp::ee::add(status, bits(a), bits(b)));
}
inline float ee_subtract(float a, float b) {
    std::uint32_t status = 0;
    return real(fp::ee::sub(status, bits(a), bits(b)));
}
inline float ee_multiply(float a, float b) {
    std::uint32_t status = 0;
    return real(fp::ee::mul(status, bits(a), bits(b)));
}
inline float ee_divide(float a, float b) {
    std::uint32_t status = 0;
    return real(fp::ee::div(status, bits(a), bits(b)));
}
} // namespace contact_math

[[nodiscard]] inline Position difference(Position a, Position b) {
    using contact_math::subtract;
    return {subtract(a.x, b.x), subtract(a.y, b.y), subtract(a.z, b.z)};
}

[[nodiscard]] inline std::uint32_t contact_dot(Position a, Position b) {
    using namespace contact_math;
    return fp::add(fp::add(fp::mul(bits(a.x), bits(b.x)), fp::mul(bits(a.y), bits(b.y))),
                   fp::mul(bits(a.z), bits(b.z)));
}

[[nodiscard]] inline float contact_length(Position p) {
    return contact_math::real(ps2::fp::sqrt(contact_dot(p, p)));
}

struct EdgeProjection {
    Position displacement;
    bool touches, proper_projection;
};

[[nodiscard]] inline EdgeProjection project_edge(Position p, Position a, Position b, float radius) {
    using namespace contact_math;
    const auto axis = difference(b, a), start = difference(p, a);
    const auto length = contact_length(axis);
    // Rounding at an edge can change the direction of the correction even
    // when the distance is smaller than one unit in the last place.
    const auto fraction = length > 0.0f ? ee_divide(real(contact_dot(start, axis)), ee_multiply(length, length)) : -1.0f;
    if (fraction >= 0.0f && fraction <= 1.0f) {
        return {difference(p, {add(a.x, multiply(fraction, axis.x)), add(a.y, multiply(fraction, axis.y)),
                               add(a.z, multiply(fraction, axis.z))}), true, true};
    }
    const bool touches = radius >= 0.0f && (contact_length(start) <= radius || contact_length(difference(p, b)) <= radius);
    return {{radius, radius, radius}, touches, false};
}

[[nodiscard]] inline Position world_vertex(Point origin, Point vertex) {
    return {contact_math::ee_add(origin.x, vertex.x), 0.0f, contact_math::ee_add(origin.z, vertex.z)};
}

// Consecutive authored edges share a vertex. Transform it only once,
// lazily: a hit on the first edge need not transform the remaining points.
class WorldFootprintEdges {
public:
    WorldFootprintEdges(const Footprint& footprint, Point origin)
        : footprint_(footprint), origin_(origin),
          first_(footprint.count ? world_vertex(origin, footprint.vertices[0]) : Position{}),
          start_(first_) {}

    [[nodiscard]] EdgeProjection project(unsigned index, Position p, float radius) {
        const auto next = index + 1;
        const auto end = next == footprint_.count ? first_ :
            world_vertex(origin_, footprint_.vertices[next]);
        const auto result = project_edge(p, start_, end, radius);
        start_ = end;
        return result;
    }

private:
    const Footprint& footprint_;
    Point origin_;
    Position first_, start_;
};

[[nodiscard]] inline bool reaches_boundary(const Footprint& shape, Point origin, Point point, float radius) {
    if (radius < 0.0f) return false;
    const Position p{point.x, 0.0f, point.z};
    WorldFootprintEdges edges(shape, origin);
    for (unsigned i = 0; i < shape.count; ++i) {
        const auto edge = edges.project(i, p, radius);
        if (edge.proper_projection ? contact_length(edge.displacement) <= radius : edge.touches) return true;
    }
    return false;
}

[[nodiscard]] inline bool disk_overlaps(const Footprint& shape, Point origin, Point center, float radius) {
    return support_detail::intersects(shape, {center.x - origin.x, center.z - origin.z}, radius);
}

inline void retract_from_contact(Position& position, Position displacement, float distance, float radius) {
    using namespace contact_math;
    if (distance == 0.0f) return;
    const auto scale = ee_divide(ee_subtract(ee_add(radius, kContactOffset), distance), distance);
    position.x = add(position.x, multiply(displacement.x, scale));
    position.z = add(position.z, multiply(displacement.z, scale));
}

struct CornerContact {
    Position displacement;
    float distance;
};

[[nodiscard]] inline CornerContact nearest_corner(const Footprint& shape, Point origin, Point center) {
    CornerContact nearest{{}, 10000.0f};
    const Position p{center.x, 0.0f, center.z};
    for (unsigned i = 0; i < shape.count; ++i) {
        const auto vertex = world_vertex(origin, shape.vertices[i]);
        const Position delta{contact_math::ee_subtract(p.x, vertex.x), 0.0f,
                             contact_math::ee_subtract(p.z, vertex.z)};
        const auto distance = contact_length(delta);
        if (distance < nearest.distance) nearest = {delta, distance};
    }
    return nearest;
}

[[nodiscard]] inline float fractional_height_band(float y, float epsilon = 0.001f) {
    namespace fp = ps2::fp;
    const auto bits = [](float v) { return std::bit_cast<std::uint32_t>(v); };
    std::uint32_t status{};
    const auto offset = fp::ee::sub(status, bits(y), bits(epsilon)) ^ fp::kSign;
    return std::bit_cast<float>(fp::ee::div(status, offset, bits(kHeightUnit)));
}

[[nodiscard]] inline int truncate_height_band(float band) {
    return std::bit_cast<std::int32_t>(ps2::fp::cvt_w_s(std::bit_cast<std::uint32_t>(band)));
}

[[nodiscard]] inline int height_band(float y) {
    return truncate_height_band(fractional_height_band(y));
}

[[nodiscard]] inline bool joins_ramp(CellIndex difference, const Surface& anchor, const Surface& other) {
    const auto toward_start = [&](unsigned shape, int orientation) {
        switch (shape) {
        case 17: return difference.x * orientation < 0;
        case 18: return difference.z * orientation > 0;
        case 19: return difference.z * orientation < 0;
        case 20: return difference.x * orientation > 0;
        default: return false;
        }
    };
    const bool same_shape = anchor.shape == other.shape;
    if (!same_shape && !toward_start(anchor.shape, 1) && !toward_start(other.shape, -1)) return false;
    return anchor.end_step == other.end_step || (same_shape &&
           (anchor.end_step == other.start_step || anchor.start_step == other.end_step));
}

struct LayerContact {
    Surface surface;
    bool force_wall;
};

[[nodiscard]] inline unsigned uncovered_shape(const ClipRules& rules, unsigned shape, unsigned covered_by) {
    return shape < kEmptyShape && covered_by < kEmptyShape ? rules[shape][covered_by] : shape;
}

// For type 0 or 1, an earlier co-located surface can hide the portion of a
// later layer that would otherwise behave as a wall. The authored coverage
// table encodes the possible combinations used by the game.
template<class World>
[[nodiscard]] inline std::optional<LayerContact> classify_layer(
        World& world, const ClipRules& rules, const ActorMovement& actor, const Position& candidate,
        CellIndex cell_index, Point origin, std::span<const Surface> layers, unsigned i) {
    Surface surface = layers[i];
    const auto category = surface.category;
    if (category >= 2) return LayerContact{surface, category == 2};
    const auto sampled_y = surface.height(origin, candidate.horizontal());
    const auto surface_band = height_band(sampled_y);
    const float top = contact_math::ee_add(candidate.y, source_height_step(float(actor.height_steps)));
    const auto clip_earlier = [&](auto covers) {
        for (auto index = i; index != 0 && surface.shape != kEmptyShape; --index) {
            const auto& covering = layers[index - 1];
            if (covers(covering.height(origin, candidate.horizontal()))) {
                surface.shape = static_cast<std::uint8_t>(uncovered_shape(rules, surface.shape, covering.shape));
            }
        }
    };
    if (category == 0) {
        if (height_band(actor.far_ground) - surface_band <= 6) {
            if (surface.start_y <= top) return std::nullopt;
            if (surface_band - height_band(actor.near_ground) > 6) return LayerContact{surface, true};
            if (candidate.y <= surface.end_y) return std::nullopt;
            return LayerContact{surface, false};
        }
        const int cutoff = height_band(actor.position.y) + 1;
        clip_earlier([&](float covered) { return height_band(covered) <= cutoff; });
    } else {
        if (surface.start_y <= top) return std::nullopt;
        if (candidate.y > source_height_step(float(surface_band))) return LayerContact{surface, true};
        clip_earlier([&](float covered) { return candidate.y <= covered + kHeightUnit + 0.001f; });
    }
    if (surface.shape == kEmptyShape) return std::nullopt;
    const int lower = truncate_height_band((fractional_height_band(actor.far_ground) - 6.0f) - 1.0f);
    if (world.wall_covered(cell_index, lower, height_band(actor.position.y))) return std::nullopt;
    return LayerContact{surface, true};
}

struct RampContact {
    CellIndex cell;
    const Surface* layer;

    [[nodiscard]] bool joins(CellIndex other_cell, const Surface& other) const {
        return joins_ramp({other_cell.x - cell.x, other_cell.z - cell.z}, *layer, other);
    }
};

struct TerrainContacts {
    std::optional<RampContact> ramp;
    bool corrected{};
};

[[nodiscard]] inline float contact_height(const Surface& surface, Point origin, Point position) {
    return std::min(surface.start_y, surface.height(origin, position));
}

template<class World>
class FieldMovement {
public:
    FieldMovement(World& world, const CollisionField* field, const ClipRules& rules,
                  ActorMovement actor, bool candidate_is_actor_position)
        : world_(world), field_(field), rules_(rules), actor_(actor),
          candidate_is_actor_position_(candidate_is_actor_position) {}

    [[nodiscard]] ActorMovement actor_at(const Position& candidate) const {
        auto actor = actor_;
        if (candidate_is_actor_position_) actor.position = candidate;
        return actor;
    }

    [[nodiscard]] bool overlaps_at(const ActorMovement& actor, const Position& probe) const {
        const auto cells = cells_for_position(probe.horizontal(), true);
        for (const auto index : std::span(cells.order).first(cells.size)) {
            const auto* cell = terrain_cell(index);
            if (!cell) continue;
            const auto layers = field_->layers(*cell);
            for (unsigned i = 0; i < layers.size(); ++i) {
                const auto hit = classify_layer(world_, rules_, actor, probe, index, cell->origin, layers, i);
                if (hit && disk_overlaps(hit->surface.footprint(), cell->origin, probe.horizontal(), actor.radius)) return true;
            }
        }
        return world_.overlaps_npcs(actor, probe) || world_.overlaps_room_objects(actor, probe);
    }

    bool try_step(Position& candidate, float& pending_height, float y, bool force_wall) const {
        pending_height = 0.0f;
        const auto actor = actor_at(candidate);
        if (force_wall || candidate.y - y > kStepClearance || actor.vertical_speed != 0.0f) return false;

        auto probe = actor.position;
        probe.y = y;
        if (overlaps_at(actor, probe)) return false;
        candidate.y = y;
        return true;
    }

    [[nodiscard]] TerrainContacts terrain_contacts(
            std::span<const CellIndex> cells, Position& candidate, float& pending_height) const {
        TerrainContacts result;
        for (const auto index : cells) {
            const auto* cell = terrain_cell(index);
            if (!cell) continue;
            const auto layers = field_->layers(*cell);
            for (unsigned i = 0; i < layers.size(); ++i) {
                const auto actor = actor_at(candidate);
                const auto hit = classify_layer(world_, rules_, actor, candidate, index, cell->origin, layers, i);
                if (!hit) continue;

                const auto& surface = hit->surface;
                const auto& footprint = surface.footprint();
                const Position horizontal{candidate.x, 0.0f, candidate.z};
                bool corner_possible = false;
                bool advance_cell = false;
                WorldFootprintEdges edges(footprint, cell->origin);
                for (unsigned edge = 0; edge < footprint.count; ++edge) {
                    const auto projection = edges.project(edge, horizontal, actor.radius);
                    corner_possible |= projection.touches;
                    const auto distance = contact_length(projection.displacement);
                    if (actor.radius < distance) continue;

                    const auto height = contact_height(surface, cell->origin, candidate.horizontal());
                    if (!result.ramp && surface.shape >= 17 && !hit->force_wall) {
                        result.ramp = RampContact{index, &layers[i]};
                        auto probe = candidate;
                        probe.y = height;
                        if (actor.vertical_speed == 0.0f && !world_.overlaps_room_objects(actor, probe)) {
                            candidate.y = height;
                            corner_possible = false;
                        }
                        break;
                    }
                    if (result.ramp && !hit->force_wall && result.ramp->joins(index, surface)) break;
                    advance_cell = try_step(candidate, pending_height, height, hit->force_wall);
                    if (!advance_cell) {
                        retract_from_contact(candidate, projection.displacement, distance, actor.radius);
                        result.corrected = true;
                    }
                    break;
                }
                if (advance_cell) break;
                if (!corner_possible || result.corrected || (result.ramp && !hit->force_wall)) continue;
                const auto corner = nearest_corner(footprint, cell->origin, candidate.horizontal());
                if (actor.radius < corner.distance) continue;
                const auto height = contact_height(surface, cell->origin, candidate.horizontal());
                if (try_step(candidate, pending_height, height, hit->force_wall)) break;
                if (surface.shape >= 17 && !hit->force_wall && candidate.y - height <= kStepClearance) {
                    if (actor.vertical_speed == 0.0f) candidate.y = height;
                    continue;
                }
                retract_from_contact(candidate, corner.displacement, corner.distance, actor.radius);
                result.corrected = true;
            }
        }
        return result;
    }

    [[nodiscard]] bool corrected_position_is_blocked(std::span<const CellIndex> cells, Position& candidate,
            float& pending_height, const std::optional<RampContact>& ramp) const {
        for (const auto index : cells) {
            const auto* cell = terrain_cell(index);
            if (!cell) continue;
            const auto layers = field_->layers(*cell);
            for (unsigned i = 0; i < layers.size(); ++i) {
                if (ramp && &layers[i] == ramp->layer) continue;
                const auto actor = actor_at(candidate);
                const auto hit = classify_layer(world_, rules_, actor, candidate, index, cell->origin, layers, i);
                if (!hit || !reaches_boundary(hit->surface.footprint(), cell->origin, candidate.horizontal(), actor.radius)) continue;
                if (ramp) {
                    if (hit->force_wall || !ramp->joins(index, hit->surface)) return true;
                } else {
                    const auto height = contact_height(hit->surface, cell->origin, candidate.horizontal());
                    if (!try_step(candidate, pending_height, height, hit->force_wall)) return true;
                }
                break;
            }
        }
        return false;
    }

    [[nodiscard]] float support_height(std::span<const CellIndex> cells, const ActorMovement& actor) const {
        const auto point = actor.position.horizontal();
        const float minimum = actor.position.y - kHeightUnit;
        float selected = 0.0f;
        for (const auto index : cells.first(std::min<std::size_t>(4, cells.size()))) {
            const auto* cell = terrain_cell(index);
            if (!cell) continue;
            for (const auto& layer : field_->layers(*cell)) {
                const auto height = contact_height(layer, cell->origin, point);
                if (height < minimum || selected <= height ||
                    !disk_overlaps(layer.footprint(), cell->origin, point, actor.radius)) continue;
                selected = height;
                if (selected == actor.position.y) return selected;
            }
        }
        return world_.object_support(actor, selected);
    }

    // The callers use the jump result to run their own actor actions and
    // effects. An in-place caller observes any change to its candidate, even
    // when the final contact prevents committing a separate destination.
    enum class Result : std::uint32_t { Moved, Blocked, Jump = 3 };

    [[nodiscard]] Result sweep(Position from, Position& candidate, float& pending_height) const {
        const auto candidates = cells_for_sweep(from.horizontal(), candidate.horizontal());
        const auto cells = std::span(candidates.order).first(candidates.size);
        auto terrain = terrain_contacts(cells, candidate, pending_height);
        const auto try_dynamic_step = [&](float height, bool force_wall) {
            return try_step(candidate, pending_height, height, force_wall);
        };
        world_.resolve_contacts(*this, candidate, pending_height, terrain.corrected, try_dynamic_step);
        if (terrain.corrected && corrected_position_is_blocked(cells, candidate, pending_height, terrain.ramp)) return Result::Blocked;
        if (!actor_.ignore_support) {
            pending_height = support_height(cells, actor_at(candidate));
            if (pending_height - candidate.y > kJumpThreshold) return Result::Jump;
            world_.set_step_control(5.0f);
        }
        return Result::Moved;
    }

private:
    [[nodiscard]] const Cell* terrain_cell(CellIndex index) const {
        const auto* cell = field_ ? field_->cell(index.x, index.z) : nullptr;
        return cell && cell->valid ? cell : nullptr;
    }

    World& world_;
    const CollisionField* field_;
    const ClipRules& rules_;
    ActorMovement actor_;
    bool candidate_is_actor_position_;
};

} // namespace at1::field_grid
