#pragma once

#include <cstdint>
#include <span>

namespace at1::effect_wave {

// Authored material dimensions and the draw's band count are independent of
// screen resolution. A wave displaces each strip across its long axis.
// These describe a local textured plane, before the ordinary scene projection.
enum class Axis { vertical_bands, horizontal_bands };
struct Surface {
    std::uint32_t texture_width{}, texture_height{};
    std::uint32_t bands{};
    float x{}, y{}, width{}, height{};
};
struct Wave {
    Axis axis{};
    // Radians at the image centre; half-period in band units (π radians).
    double phase{}, half_period{};
    float amplitude{};
};
struct Strip {
    float x0, y0, x1, y1; // local geometry, not an output sample grid
    float u0, v0, u1, v1; // normalized UVs in an independently owned source
};

// Either writes exactly one strip per band, in authored order, or rejects the
// entire input. One consuming material draw can rasterize the resulting mesh.
// No texture memory, frame number, animation ID or device state is inspected.
bool compose(const Surface &surface, const Wave &wave, std::span<Strip> strips) noexcept;

} // namespace at1::effect_wave
