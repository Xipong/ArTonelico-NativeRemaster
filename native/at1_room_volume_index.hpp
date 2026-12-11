#pragma once

#include "at1_room_geometry.hpp"
#include "at1_room_objects.hpp"
#include "ps2/memory.hpp"

namespace ps2::at1_room_volume_index {

namespace motion = ::at1::field_grid;
using ::at1::field::active_room_objects;
using ::at1::field::RoomSlotMask;

[[nodiscard]] inline std::uint32_t descriptor(std::uint32_t object) {
    return 0x7ed570u + 40u * std::bit_cast<std::int16_t>(ld16(object + 172));
}

// Each axis indexes a slot over its covered buckets. Both axes must match.
// The room geometry owns the extents. Flags and kind remain on the game object.
class VolumeIndex {
    struct BucketRange {
        int first = 0, last = -1;
        bool unbounded = false;
        bool operator==(const BucketRange&) const = default;
    };

    static constexpr double bucket_size = 2.0 * motion::kCellSize;
    static constexpr double coordinate_limit = 65536.0;
    // bucket_range admits only this bounded interval. Include the negative
    // fractional bucket below truncation and keep zero as the middle slot.
    static constexpr int bucket_origin = int(coordinate_limit / bucket_size) + 1;

    struct Axis {
        std::array<RoomSlotMask, 2 * bucket_origin + 1> buckets{};
        std::array<BucketRange, RoomSlotMask::end> slot_ranges{};
        RoomSlotMask unbounded;

        bool replace(unsigned slot, BucketRange next) {
            const auto prior = slot_ranges[slot];
            if (prior == next) return false;
            if (!prior.unbounded) {
                for (int bucket = prior.first; bucket <= prior.last; ++bucket)
                    buckets[bucket_origin + bucket].set(slot, false);
            }
            if (!next.unbounded) {
                for (int bucket = next.first; bucket <= next.last; ++bucket)
                    buckets[bucket_origin + bucket].set(slot, true);
            }
            unbounded.set(slot, next.unbounded);
            slot_ranges[slot] = next;
            return true;
        }

        [[nodiscard]] RoomSlotMask candidates(BucketRange range) const {
            if (range.unbounded) return active_room_objects.occupied();
            auto result = unbounded;
            for (int bucket = range.first; bucket <= range.last; ++bucket) {
                const auto& slots = buckets[bucket_origin + bucket];
                for (unsigned word = 0; word < result.words.size(); ++word) {
                    result.words[word] |= slots.words[word];
                }
            }
            return result;
        }
    };

    static BucketRange bucket_range(double first, double last) {
        if (!(first >= -coordinate_limit && last <= coordinate_limit)) return {.unbounded = true};
        const auto low = static_cast<int>(std::floor(first / bucket_size));
        const auto high = static_cast<int>(std::floor(last / bucket_size));
        // A wide interval contributes to the axis without allocating a row per bucket.
        if (high - low > 32) return {.unbounded = true};
        return {low, high};
    }

    static BucketRange bucket_range_for_extent(float first, float last, float world_first, float world_last) {
        if (!std::isfinite(first) || !std::isfinite(last) ||
            !std::isfinite(world_first) || !std::isfinite(world_last)) return {.unbounded = true};
        // A cell probe uses the authored grid coordinates, while a disk probe
        // uses the same bounds after the game's rounded world conversion.
        const double a = double(first) * motion::kCellSize, b = double(last) * motion::kCellSize;
        return bucket_range(std::min({a, b, double(world_first), double(world_last)}),
                            std::max({a, b, double(world_first), double(world_last)}));
    }

    static std::array<BucketRange, 2> index_extent(const at1_room_geometry::RoomGeometry::Volume& volume) {
        const auto bounds = volume.extent.cells();
        const auto [left, near, right, far] = volume.world;
        // The narrow-phase footprint test accepts collinear points along a collapsed
        // contour, including a contour made of one repeated point.
        if (left == right || near == far) return {BucketRange{.unbounded = true}, BucketRange{.unbounded = true}};
        return {bucket_range_for_extent(bounds.left, bounds.right, left, right),
                bucket_range_for_extent(bounds.near, bounds.far, near, far)};
    }

    [[nodiscard]] RoomSlotMask candidates(BucketRange x, BucketRange z) const {
        auto result = x_.candidates(x);
        if (result.next(0) == RoomSlotMask::end) return result;
        const auto depth = z_.candidates(z);
        for (unsigned word = 0; word < result.words.size(); ++word) result.words[word] &= depth.words[word];
        return result;
    }

    // A guest collision loop asks for the next slot after each narrow-phase
    // callback. Keep the last mask for each query on the EE owner, so an
    // unchanged probe can resume without rebuilding it.
    template<std::size_t N>
    struct Query {
        std::array<std::uint32_t, N> key{};
        RoomSlotMask mask;
        bool valid{};

        template<class Build>
        RoomSlotMask get(std::array<std::uint32_t, N> probe, Build build) {
            if (!valid || key != probe) {
                mask = build();
                key = probe;
                valid = true;
            }
            return mask;
        }
    };

    Axis x_, z_;
    mutable Query<3> cell_query_, disk_query_;
    mutable Query<6> translated_query_;

    void invalidate_queries() {
        cell_query_.valid = disk_query_.valid = translated_query_.valid = false;
    }

public:
    void erase(unsigned slot) {
        invalidate_queries();
        x_.replace(slot, {});
        z_.replace(slot, {});
    }

    void clear() {
        invalidate_queries();
        x_ = {};
        z_ = {};
    }

    void changed(std::uint32_t object) {
        const auto [first, last] = active_room_objects.memberships(object);
        if (first == last) return;
        const auto [x, z] = index_extent(at1_room_geometry::geometry.at(object));
        bool changed = false;
        for (auto it = first; it != last; ++it) {
            changed |= x_.replace(it->second, x);
            changed |= z_.replace(it->second, z);
        }
        // A query owns bucket membership, not the exact collider extent.
        // Narrow-phase callers still read the current geometry. Vertical
        // motion and motion inside the same buckets cannot change this mask.
        if (changed) invalidate_queries();
    }

    void rebuild() {
        clear();
        for (auto slot = active_room_objects.next(0); slot != RoomSlotMask::end; slot = active_room_objects.next(slot + 1)) {
            const auto [x, z] = index_extent(at1_room_geometry::geometry.at(active_room_objects.at(slot)));
            x_.replace(slot, x);
            z_.replace(slot, z);
        }
    }

    [[nodiscard]] RoomSlotMask cell(motion::CellIndex cell, unsigned width = 0) const {
        const auto axis = [width](int value) {
            return bucket_range(double(value) * motion::kCellSize, (double(value) + width) * motion::kCellSize);
        };
        return cell_query_.get({std::uint32_t(cell.x), std::uint32_t(cell.z), width},
                               [&] { return candidates(axis(cell.x), axis(cell.z)); });
    }

    [[nodiscard]] RoomSlotMask authored_bounds(motion::Bounds bounds) const {
        const auto axis = [](float a, float b) {
            if (!std::isfinite(a) || !std::isfinite(b)) return BucketRange{.unbounded = true};
            return bucket_range(double(std::min(a, b)) * motion::kCellSize,
                                double(std::max(a, b)) * motion::kCellSize);
        };
        return candidates(axis(bounds.left, bounds.right), axis(bounds.near, bounds.far));
    }

    [[nodiscard]] RoomSlotMask translated(const at1_room_geometry::Extent& extent,
                                          std::uint32_t dx, std::uint32_t dz) const {
        using at1_room_geometry::Plane;
        return translated_query_.get({extent.word(Plane::Left), extent.word(Plane::Near),
                                      extent.word(Plane::Right), extent.word(Plane::Far), dx, dz}, [&] {
            // These projections never publish floating-point status to the EE.
            std::uint32_t status = 0;
            const auto shifted = [&](Plane plane, std::uint32_t delta) {
                return std::bit_cast<float>(fp::ee::add(status, delta, extent.word(plane)));
            };
            auto result = authored_bounds(extent.cells());
            const auto destination = authored_bounds({shifted(Plane::Left, dx), shifted(Plane::Near, dz),
                                                      shifted(Plane::Right, dx), shifted(Plane::Far, dz)});
            for (unsigned i = 0; i < result.words.size(); ++i) result.words[i] |= destination.words[i];
            return result;
        });
    }

    [[nodiscard]] RoomSlotMask disk(motion::Point center, float radius) const {
        if (!std::isfinite(center.x) || !std::isfinite(center.z) || !std::isfinite(radius)) {
            return active_room_objects.occupied();
        }
        // Round outward by one world unit. In this coordinate range it covers
        // EE projection and distance rounding before the exact edge test.
        return disk_query_.get({std::bit_cast<std::uint32_t>(center.x), std::bit_cast<std::uint32_t>(center.z),
                                std::bit_cast<std::uint32_t>(radius)}, [&] {
            const double extent = 1.0 + std::max(0.0f, radius);
            return candidates(bucket_range(center.x - extent, center.x + extent),
                              bucket_range(center.z - extent, center.z + extent));
        });
    }
};

inline VolumeIndex index;

} // namespace ps2::at1_room_volume_index
