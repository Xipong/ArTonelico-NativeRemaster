#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <optional>

namespace at1::field_grid {

// Retail field collision grid, not a navigation mesh. A cell may contain
// several overlapping surfaces. The flags alone do not prove traversability.
struct Record {
    std::uint8_t tag{};
    std::uint8_t height0{};
    std::uint8_t height1{};

    [[nodiscard]] constexpr unsigned shape() const { return tag & 31u; }
    [[nodiscard]] constexpr unsigned collision_category() const { return (tag >> 5u) & 3u; }
};

struct Point { float x{}, z{}; };

struct Footprint {
    std::array<Point, 4> vertices{};
    std::uint8_t count{}; // Zero means unrecognized.
};

inline constexpr float kCellSize = 0x1.21a186p+6f;
inline constexpr float kHeightUnit = 0x1.a70876p+3f;

namespace detail {

inline constexpr Point A{0, 0}, B{kCellSize / 2, 0}, C{kCellSize, 0};
inline constexpr Point D{0, kCellSize / 2}, E{kCellSize / 2, kCellSize / 2}, F{kCellSize, kCellSize / 2};
inline constexpr Point G{0, kCellSize}, H{kCellSize / 2, kCellSize}, I{kCellSize, kCellSize};

constexpr Footprint tri(Point a, Point b, Point c) { return {{a,b,c,{}},3}; }
constexpr Footprint quad(Point a, Point b, Point c, Point d) { return {{a,b,c,d},4}; }

} // namespace detail

// Local X/Z coordinates relative to the cell origin, in retail vertex order.
[[nodiscard]] constexpr Footprint decode_footprint(Record record) {
    using namespace detail;
    switch (record.shape()) {
    case 0: return quad(A, G, I, C);
    case 1: return quad(A, G, H, B);
    case 2: return quad(B, H, I, C);
    case 3: return quad(A, D, F, C);
    case 4: return quad(D, G, I, F);
    case 5: return quad(D, G, H, E);
    case 6: return quad(B, E, F, C);
    case 7: return quad(E, H, I, F);
    case 8: return quad(A, D, E, B);
    case 9: return tri(A, G, I);
    case 10: return tri(A, I, C);
    case 11: return tri(G, I, C);
    case 12: return tri(A, G, C);
    case 13: return tri(A, G, E);
    case 14: return tri(G, I, E);
    case 15: return tri(A, E, C);
    case 16: return tri(C, E, I);
    case 17: return quad(A, G, I, C);
    case 18: return quad(A, G, I, C);
    case 19: return quad(A, G, I, C);
    case 20: return quad(A, G, I, C);
    default: return {};
    }
}

// Positive encoded heights go in negative world Y. This is the height
// function, not a hit test: it can extrapolate before the start of a ramp
// and does not reject points outside the footprint.
[[nodiscard]] inline std::optional<float> decode_height(
    Record record, std::int32_t cell_x, std::int32_t cell_z, Point world) {
    const unsigned shape = record.shape();
    if (shape > 20u || !std::isfinite(world.x) || !std::isfinite(world.z)) return std::nullopt;
    const float y1 = -static_cast<float>(record.height1) * kHeightUnit;
    if (shape < 17u) return y1;

    float t;
    if (shape == 17u || shape == 20u) {
        t = (world.x - static_cast<float>(cell_x) * kCellSize) / kCellSize;
        if (shape == 17u) t = 1.0f - t;
    } else {
        t = (world.z - static_cast<float>(cell_z) * kCellSize) / kCellSize;
        if (shape == 19u) t = 1.0f - t;
    }
    if (t >= 1.0f) return y1;
    const float y0 = -static_cast<float>(record.height0) * kHeightUnit;
    const float delta = -static_cast<float>(static_cast<int>(record.height1) -
                                             static_cast<int>(record.height0)) * kHeightUnit;
    const float y = y0 + delta * t;
    if (!std::isfinite(y)) return std::nullopt;
    return y > 0.0f ? 0.0f : y;
}

} // namespace at1::field_grid
