#pragma once

#include <array>
#include <span>
#include <vector>

namespace external_uv {

// Test-only raster input, constructed from the original GS primitive. XY is
// clip space at W=1, UV is the source's 16-bit fixed-point coordinate / 4096.
// Neither the native effect recipe nor its geometry/renderer is involved.
struct Vertex {
    float x{},y{},u{},v{};
    bool operator==(const Vertex &) const=default;
};
struct Primitive {
    std::array<Vertex,6> vertices{};
    unsigned count{},width{},height{};
    bool operator==(const Primitive &) const=default;
};
struct Raster {
    unsigned left{},top{},width{},height{};
    // Pixel rows inside the conservative bounding box, in original 16-bit
    // fixed-point UV units. Both components are NaN for an uncovered pixel.
    std::vector<std::array<float,2>> uv;
};

// One minimal WebGPU pipeline and one readback for all primitive rectangles.
// This supplies PC coverage/interpolation only: source texture sampling,
// material arithmetic, destination tests and ordered writes remain scalar.
std::vector<Raster> rasterize(std::span<const Primitive> primitives);

} // namespace external_uv
