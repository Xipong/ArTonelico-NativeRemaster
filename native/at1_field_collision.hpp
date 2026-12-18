#pragma once

#include "at1_field_grid.hpp"
#include "at1_source_ram_view.hpp"
#include "ps2/fpu.hpp"

#include <algorithm>
#include <bit>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace at1::field_grid {

inline constexpr std::uint32_t kActiveField = 0xD088A0;
using Bytes = ::at1::source_ui::SourceRamView;

struct Plane { double y, dx, dz; };

struct Surface {
    std::uint8_t shape{}, category{}, start_step{}, end_step{};
    float start_y{}, end_y{}, delta{};
    Plane picking_plane{};

    [[nodiscard]] const Footprint& footprint() const {
        return decode_footprint(Record{shape});
    }

    [[nodiscard]] static Plane make_plane(Record record) {
        const double start = -double(record.height0) * kHeightUnit;
        const double end = -double(record.height1) * kHeightUnit;
        const double slope = (end - start) / kCellSize;
        switch (record.shape()) {
        case 17: return {end, -slope, 0.0};
        case 18: return {start, 0.0, slope};
        case 19: return {end, 0.0, -slope};
        case 20: return {start, slope, 0.0};
        default: return {end, 0.0, 0.0};
        }
    }

    // The guest queries compare layer heights inclusively at exact height
    // steps. Keep their source rounding at that gameplay boundary.
    [[nodiscard]] float height(Point origin, Point query) const {
        if (shape < 17 || shape > 20) return end_y;
        namespace ee = ps2::fp::ee;
        const bool along_x = shape == 17 || shape == 20;
        const auto bits = [](float value) { return std::bit_cast<std::uint32_t>(value); };
        std::uint32_t status = 0;
        const auto offset = ee::sub(status, bits(along_x ? query.x : query.z),
                                    bits(along_x ? origin.x : origin.z));
        auto t = ee::div(status, offset, bits(kCellSize));
        if (shape == 17 || shape == 19) t = ee::sub(status, bits(1.0f), t);
        if (std::bit_cast<float>(t) >= 1.0f) return end_y;
        const auto y = std::bit_cast<float>(ee::madd(status, bits(start_y), bits(delta), t));
        return y > 0.0f ? 0.0f : y;
    }
};

[[nodiscard]] inline constexpr float source_height_step(float step) {
    std::uint32_t status = 0;
    return std::bit_cast<float>(ps2::fp::ee::mul(status, std::bit_cast<std::uint32_t>(-step),
                                                std::bit_cast<std::uint32_t>(kHeightUnit)));
}

[[nodiscard]] inline float source_cell_axis(float cells) {
    std::uint32_t status = 0;
    return std::bit_cast<float>(ps2::fp::ee::mul(status, std::bit_cast<std::uint32_t>(cells),
                                                std::bit_cast<std::uint32_t>(kCellSize)));
}

namespace collision_detail {

// Byte heights and their difference are in [-255, 255]. Produce the table
// with the source multiplier, including its rounding and signed zero.
inline constexpr auto authored_height = [] {
    std::array<float, 511> heights{};
    for (int step = -255; step <= 255; ++step) {
        heights[step + 255] = source_height_step(float(step));
    }
    return heights;
}();

} // namespace collision_detail

[[nodiscard]] inline Surface decode_surface(Record record) {
    const auto& height = collision_detail::authored_height;
    return {static_cast<std::uint8_t>(record.shape()), static_cast<std::uint8_t>(record.collision_category()),
            record.height0, record.height1, height[255u + record.height0], height[255u + record.height1],
            height[255u + record.height1 - record.height0], Surface::make_plane(record)};
}

struct Cell {
    std::uint32_t first{};
    unsigned size{};
    Point origin{};
    bool valid = true;
};

struct Source {
    const void* ram{};
    std::uint32_t header{}, cells{};
    bool operator==(const Source&) const = default;
};

namespace collision_source {

[[nodiscard]] inline bool has(Bytes ram, std::size_t address, std::size_t size) {
    return address <= ram.size() && size <= ram.size() - address;
}

[[nodiscard]] inline bool overlaps(std::size_t a, std::size_t n, std::size_t b, std::size_t m) {
    return a <= b ? b - a < n : a - b < m;
}

[[nodiscard]] inline std::uint32_t read32(Bytes ram, std::size_t address) {
    return ram.u32(static_cast<std::uint32_t>(address));
}

[[nodiscard]] inline Source identify(Bytes ram, std::uint32_t map) {
    if (!map || (map & 3u) || !has(ram, map, 20)) return {};
    const auto header = read32(ram, map);
    const auto cells = read32(ram, map + 12);
    const auto size = 8u * ((header >> 16) & 255u) * (header >> 24);
    if ((header & 0xFFFFu) == 0xFFFFu || !size || !cells || (cells & 3u) ||
        !has(ram, cells, size) || overlaps(cells, size, map, 20)) return {ram.identity(), header, 0};
    return {ram.identity(), header, cells};
}

} // namespace collision_source

// Published geometry has no pointers into guest cells or their layer arrays.
// The authored X/Z grid is the spatial index and layer order is retained.
class CollisionField {
public:
    [[nodiscard]] static CollisionField import(Bytes ram, std::uint32_t map, Source source) {
        using namespace collision_source;
        CollisionField field;
        field.width_ = (source.header >> 16) & 255u;
        field.depth_ = source.header >> 24;
        // X and Z share the same quantized axis. Evaluate each distinct
        // coordinate once, keeping the source rounding for every cell.
        std::array<float, 256> axis;
        for (int i = 0; i < std::max(field.width_, field.depth_); ++i)
            axis[i] = source_cell_axis(float(i));
        field.cells_.resize(field.width_ * field.depth_);
        field.surfaces_.reserve(field.cells_.size());
        const auto cell_bytes = 8u * field.cells_.size();
        for (std::size_t index = 0; index < field.cells_.size(); ++index) {
            const auto address = source.cells + index * 8;
            const auto count = ram[address];
            auto& cell = field.cells_[index];
            cell.origin = {axis[index % field.width_], axis[index / field.width_]};
            if (!count) continue;
            auto records = read32(ram, address + 4);
            if (!records || !has(ram, records, count * 3u) ||
                overlaps(records, count * 3u, source.cells, cell_bytes) ||
                overlaps(records, count * 3u, map, 20)) {
                cell.valid = false;
                continue;
            }
            cell.first = static_cast<std::uint32_t>(field.surfaces_.size());
            cell.size = count;
            for (unsigned i = 0; i < count; ++i, records += 3) {
                const Record record{ram[records], ram[records + 1], ram[records + 2]};
                field.surfaces_.push_back(decode_surface(record));
            }
        }
        return field;
    }

    [[nodiscard]] int width() const { return width_; }
    [[nodiscard]] int depth() const { return depth_; }

    [[nodiscard]] const Cell* cell(int x, int z) const {
        if (x < 0 || z < 0 || x >= width_ || z >= depth_) return nullptr;
        return &cells_[static_cast<std::size_t>(z) * width_ + x];
    }

    [[nodiscard]] std::span<const Surface> layers(const Cell& cell) const {
        return std::span(surfaces_).subspan(cell.first, cell.size);
    }

    // The point-height consumers use all layers in the containing cell, with
    // no footprint predicate. The spawning query restricts them to flat,
    // category-zero layers. Movement/selection have separate spatial rules.
    [[nodiscard]] float sample_height(const Cell& cell, Point query, float threshold, bool flat_floor) const {
        float selected = flat_floor ? 1.0f : 0.0f;
        for (const auto& layer : layers(cell)) {
            if (flat_floor && (layer.category || layer.shape >= 17)) continue;
            const auto height = layer.height(cell.origin, query);
            if (height >= threshold && height < selected) selected = height;
        }
        return selected;
    }

    [[nodiscard]] bool obstructed(const Cell& cell, int lower, int upper) const {
        for (const auto& layer : layers(cell)) {
            if (layer.category == 2 || (lower < layer.end_step && layer.start_step < upper)) return true;
        }
        return false;
    }

private:
    int width_{}, depth_{};
    std::vector<Cell> cells_;
    std::vector<Surface> surfaces_;
};

// EE-owned, shared by gameplay and pointer selection. The original loader
// explicitly retires the preceding allocation and publishes its replacement.
// A restored RAM image is imported lazily on the first consumer's query.
class CollisionOwner {
public:
    [[nodiscard]] const CollisionField* field(Bytes ram, std::uint32_t map) {
        if (unloading_) return nullptr;
        const auto source = collision_source::identify(ram, map);
        if (source != source_ || map_ != map) {
            std::optional<CollisionField> next;
            if (source.cells) next.emplace(CollisionField::import(ram, map, source));
            field_ = std::move(next);
            source_ = source;
            map_ = map;
            ++generation_;
        }
        return field_ ? &*field_ : nullptr;
    }

    void reset() {
        field_.reset();
        source_ = {};
        map_ = 0;
        unloading_ = false;
        ++generation_;
    }

    void retire() {
        reset();
        unloading_ = true;
    }

    [[nodiscard]] std::uint64_t generation() const { return generation_; }

private:
    Source source_{};
    std::uint32_t map_{};
    std::uint64_t generation_{};
    bool unloading_{};
    std::optional<CollisionField> field_;
};

inline CollisionOwner& collision_owner() {
    static CollisionOwner owner;
    return owner;
}

} // namespace at1::field_grid
