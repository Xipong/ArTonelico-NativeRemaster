#include "texture_address.glsl"

ivec2 indexed_composite_cell(vec2 pos, uint setup) {
    // Recover the integer GS cell at the host sample centre, including the
    // inverse of scene_project_x. Integer arithmetic keeps exact boundaries
    // independent of interpolator rounding, including odd target extents.
    ivec2 p = 2 * ivec2(pos) + ivec2(1);
    int width = int(setups[setup + 46u]);
    uint xform = setups[setup + 47u];
    uint sampling = setups[setup + 41u];
    int x;
    uint projection = setups[setup + 50u];
    if (projection > 1u) {
        x = projected_sprite_cell_x(p.x, width, xform, projection);
    } else {
        bool wide = (xform & 1u) != 0u;
        int shift = int(xform) >> 1u;
        int n = (wide ? 4 * p.x - width : p.x) * int(view.x) - 8 * shift * width;
        int d = (wide ? 6 : 2) * width;
        x = (n < 0 ? n - d + 1 : n) / d;
    }
    int ny = p.y * int(view.y);
    int dy = 2 * int(view.z);
    int y = ny / dy;
    // Reflect the integer source cell after undoing projection/placement.
    // Reflecting the continuous UV would still read the next V row too soon.
    bool mirror_u = (sampling & 1024u) != 0u;
    bool mirror_v = (sampling & 8192u) != 0u;
    ivec2 cell = ivec2(mirror_u ? -x : x, mirror_v ? -y : y);
    cell += ivec2(setups[setup + 44u], setups[setup + 45u]);
    return cell / ((sampling & 16384u) != 0u ? 2 : 1);
}

ivec2 decoded_point_cell(uint b, uint source, vec2 pos, vec2 uv, ivec2 size, uvec2 mode, uvec2 mn, uvec2 mx, vec4 world_bounds) {
    ivec2 xy = ivec2(floor(uv));
    if ((source & 64u) != 0u) xy = indexed_composite_cell(pos, b);
    if ((source & 4u) != 0u) {
        uvec2 bounds = uvec2(setups[b + 42u], setups[b + 43u]);
        bool world = (source & 262144u) != 0u;
        ivec2 low = world ? ivec2(world_bounds.xy) : ivec2(bounds & 65535u);
        ivec2 high = world ? ivec2(world_bounds.zw) : ivec2(bounds >> 16u);
        xy = clamp(xy, low, high);
    }
    return ivec2(wrap_coord(xy.x, size.x, mode.x, mn.x, mx.x),
                 wrap_coord(xy.y, size.y, mode.y, mn.y, mx.y));
}
