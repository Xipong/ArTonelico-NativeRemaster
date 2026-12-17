// The outer column supplies a low-frequency light field, not a row-by-row
// extrusion. Interpolate between eight-row averages in full image space,
// including at boundaries between the 32-row sprite bands. Keep arithmetic
// identical to the CPU descriptor publication in at1_backdrop_layout.hpp.
uvec3 backdrop_surround(uvec3 edge, int column, int y, int height, vec2 chart,
                        uint distance_px, uint fade, uvec3 tint) {
    if (distance_px == 0u) return edge;
    if (distance_px >= fade) return tint;
    int knot = ((y + 4) / 8) * 8;
    uint phase = 2u * uint((y + 4) % 8) + 1u;
    int lo = max(knot - 8, 0), hi = clamp(knot, 0, max(0, height - 8));
    uvec3 a = uvec3(0u), b = uvec3(0u);
    for (int i = 0; i < 8; ++i) {
        a += backdrop_edge(column, min(lo + i, height - 1), chart);
        b += backdrop_edge(column, min(hi + i, height - 1), chart);
    }
    uvec3 light = (a * (16u - phase) + b * phase + 64u) / 128u;
    uint blend = min(distance_px, 6u);
    uvec3 source = (edge * (6u - blend) + light * blend + 3u) / 6u;
    return (source * (fade - distance_px) + tint * distance_px) / fade;
}
