#pragma once

#include "at1_field_volumes.hpp"
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"
#include "ps2/state.hpp"

#include <unordered_map>
#include <vector>

namespace ps2::at1_room_geometry {

namespace motion = ::at1::field_grid;

enum class Plane : unsigned { Left, Near, Bottom, Right, Far, Top };

struct Extent {
    std::array<std::uint32_t, 6> planes{};

    [[nodiscard]] std::uint32_t word(Plane plane) const { return planes[static_cast<unsigned>(plane)]; }
    [[nodiscard]] float coordinate(Plane plane) const { return std::bit_cast<float>(word(plane)); }

    [[nodiscard]] motion::Bounds cells() const {
        return {coordinate(Plane::Left), coordinate(Plane::Near), coordinate(Plane::Right), coordinate(Plane::Far)};
    }

    [[nodiscard]] motion::Bounds world() const {
        const auto bounds = cells();
        return {motion::source_cell_axis(bounds.left), motion::source_cell_axis(bounds.near),
                motion::source_cell_axis(bounds.right), motion::source_cell_axis(bounds.far)};
    }
};

class RoomGeometry {
public:
    struct Volume {
        Extent extent;
        motion::Bounds world;
    };

    [[nodiscard]] const Volume& at(std::uint32_t object) const { return volumes_.at(object); }

    void put(std::uint32_t object, const Extent& extent) {
        volumes_.insert_or_assign(object, Volume{extent, extent.world()});
    }

    void set(std::uint32_t object, Plane plane, std::uint32_t bits) {
        auto& volume = volumes_.at(object);
        volume.extent.planes[static_cast<unsigned>(plane)] = bits;
        volume.world = volume.extent.world();
    }

    bool erase(std::uint32_t object) { return volumes_.erase(object) != 0; }
    void clear() { volumes_.clear(); }

    void state(state::Stream& stream, std::span<const std::uint32_t> active_objects) {
        stream.tag("roomgeom");
        auto count = static_cast<std::uint32_t>(volumes_.size());
        stream.pod(count);
        if (count > kRamSize / 624u) throw std::runtime_error("invalid room volume count in checkpoint");
        if (stream.loading()) {
            std::unordered_map<std::uint32_t, Volume> loaded;
            loaded.reserve(count);
            for (std::uint32_t i = 0; i < count; ++i) {
                std::uint32_t object{};
                Extent extent{};
                stream.pod(object);
                stream.pod(extent.planes);
                if (!object || (object & 15u) || object > kRamSize - 624 ||
                    !loaded.emplace(object, Volume{extent, extent.world()}).second) {
                    throw std::runtime_error("invalid room volume in checkpoint");
                }
            }
            for (const auto object : active_objects) {
                if (object && !loaded.contains(object)) throw std::runtime_error("checkpoint room slot has no geometry");
            }
            volumes_.swap(loaded);
            return;
        }
        std::vector<std::uint32_t> objects;
        objects.reserve(count);
        for (const auto& entry : volumes_) objects.push_back(entry.first);
        std::sort(objects.begin(), objects.end());
        for (auto object : objects) {
            auto planes = volumes_.at(object).extent.planes;
            stream.pod(object);
            stream.pod(planes);
        }
    }

private:
    std::unordered_map<std::uint32_t, Volume> volumes_;
};

inline RoomGeometry geometry;

[[nodiscard]] inline std::uint32_t word(std::uint32_t object, Plane plane) {
    return geometry.at(object).extent.word(plane);
}

// The temporary script transaction keeps the six values it restores after the
// command queue runs. The guest stack contains only this continuation payload.
inline void snapshot(std::uint32_t object, std::uint32_t destination) {
    const auto& extent = geometry.at(object).extent;
    for (unsigned i = 0; i < extent.planes.size(); ++i) st32(destination + i * 4, extent.planes[i]);
}

inline std::uint32_t snapshot_source(Cpu& c, std::uint32_t object, unsigned stack_offset,
                                     std::uint32_t continuation, std::uint32_t next) {
    // The cursor distinguishes a fresh capture from a scheduler return. A
    // companion object is captured only after the first object's suspension.
    const bool first_of_pair = continuation == 0x1c4010;
    if (c.r[15].w[0] == object) {
        snapshot(object, c.r[29].w[0] + stack_offset);
        set32(c.r[15], object + 576);
        c.budget -= first_of_pair ? 186 : 171;
        if (c.budget < 0 && preempt(c)) {
            c.pc = continuation | kUnwind;
            return 0;
        }
    }
    if (first_of_pair) set32(c.r[15], c.r[17].w[0]);
    else c.budget -= 12; // Final six LD/SD pairs after the copy loop.
    return next;
}

[[nodiscard]] inline Extent load_extent(std::uint32_t address) {
    Extent extent;
    for (unsigned i = 0; i < extent.planes.size(); ++i) extent.planes[i] = ld32(address + i * 4);
    return extent;
}

inline void translate(std::uint32_t object, std::uint32_t& fcr31,
                      std::uint32_t dx, std::uint32_t dz, std::uint32_t dy) {
    Extent next = geometry.at(object).extent;
    const std::uint32_t delta[3]{dx, dz, dy};
    for (unsigned i = 0; i < 3; ++i) {
        next.planes[i] = fp::ee::add(fcr31, delta[i], next.planes[i]);
        next.planes[i + 3] = fp::ee::add(fcr31, delta[i], next.planes[i + 3]);
    }
    geometry.put(object, next);
}

inline void construct(std::uint32_t object, std::uint32_t authored, std::uint32_t& fcr31) {
    const auto kind = std::bit_cast<std::int16_t>(ld16(authored));
    const auto defaults = 0x7ed570u + 40u * kind;
    const auto unset = ld32(0xa100b0u);
    auto extent = load_extent(authored + 4);
    for (unsigned axis = 0; axis < 3; ++axis) {
        auto& upper = extent.planes[axis + 3];
        const bool use_default = fp::key(upper) == fp::key(unset);
        fcr31 = (fcr31 & ~kFpuCondition) | (use_default ? kFpuCondition : 0);
        if (use_default) upper = fp::ee::add(fcr31, extent.planes[axis], ld32(defaults + 4 + 4 * axis));
    }
    geometry.put(object, extent);
}

inline void construct_source(Cpu& c, std::uint32_t object, std::uint32_t authored) {
    construct(object, authored, c.fcr31);
}

} // namespace ps2::at1_room_geometry
