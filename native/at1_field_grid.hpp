#pragma once

#include <array>
#include <cstdint>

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

inline constexpr std::array footprints{
    quad(A,G,I,C), quad(A,G,H,B), quad(B,H,I,C), quad(A,D,F,C),
    quad(D,G,I,F), quad(D,G,H,E), quad(B,E,F,C), quad(E,H,I,F),
    quad(A,D,E,B), tri(A,G,I), tri(A,I,C), tri(G,I,C), tri(A,G,C),
    tri(A,G,E), tri(G,I,E), tri(A,E,C), tri(C,E,I),
};
inline constexpr Footprint empty_footprint{};

} // namespace detail

// Local X/Z coordinates relative to the cell origin, in retail vertex order.
[[nodiscard]] constexpr const Footprint& decode_footprint(Record record) {
    using namespace detail;
    const unsigned shape = record.shape();
    if (shape < footprints.size()) return footprints[shape];
    return shape <= 20 ? footprints[0] : empty_footprint;
}

} // namespace at1::field_grid
