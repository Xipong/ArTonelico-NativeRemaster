#pragma once

#include "hse_source.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <span>

namespace at1::hse_geometry {

// The effective actor at entry to the retail 2f0a3fe2 HSE author (0x126328),
// after any owner-side rewrite of position/scale. XY uses the author's 1/16
// units; the owner chooses the coordinate origin and supplies depth/material.
struct Origin {
    std::int32_t x16{}, y16{};
};
struct Transform {
    Origin origin{};
    float x_scale{1}, y_scale{1};
    std::int16_t rotation{}; // actor +132, 4096 units per turn
    bool flip_x{}, flip_y{}; // actor +148, bits 1 and 2
};

// Source 0x12645c: normal 2D origin from actor +12/+14. On the other
// branch (actor +148 bit 4), those fields are already in 1/16 units.
constexpr Origin origin_2d(std::int16_t x, std::int16_t y) noexcept {
    return {(x + 1728) * 16, (y + 1824) * 16};
}

struct SinCos {
    float sin, cos;
};
struct Trig {
    // Exact source sine/cosine for the supplied radians from the retail author.
    // No host-libm fallback. Null/unavailable is valid only where unused.
    void *context{};
    std::optional<SinCos> (*sample)(void *, float radians) noexcept{};
};

struct Vertex {
    std::int32_t x16, y16;  // author coordinate grid, not clip space
    std::uint16_t u16, v16; // image texels in 1/16 units, not normalized UV
};
struct Quad {
    std::uint32_t part_offset;
    std::uint16_t image;
    // In authored strip order: 00, 10, 01, 11. These suffixes refer to
    // unflipped local corners, not screen extrema or ascending UVs.
    std::array<Vertex, 4> vertices;
};

// One unit quad with source-derived instance coefficients. Geometry is always
// (-1,-1), (1,-1), (-1,1), (1,1); the vertex shader applies these rows, the
// original EE addition/truncation, and the atlas interval. Camera/actor changes
// therefore update parameters without rebuilding or uploading four corners.
struct Instance {
    std::array<float,4> x{}, y{}; // center, horizontal coefficient, vertical coefficient, unused
    std::array<std::int32_t,4> uv16{}; // u0,v0,u1,v1
    std::array<std::int32_t,4> axis{}; // exact integer center XY, half extents XY
    bool quantize{};
};
std::optional<Instance> instance(const hse_source::Pose &,const hse_source::Part &,
                               const Transform &,Trig = {}) noexcept;

// Build one quad per part in the current cel, in input order. Supports the
// source's 256x256 atlas domain. Rejection leaves the entire output unchanged.
// No asset lookup, animation update, depth/alpha inference, or rendering.
bool build(const hse_source::Pose &pose, const Transform &transform,
           std::span<Quad> output, Trig trig = {}) noexcept;

} // namespace at1::hse_geometry
