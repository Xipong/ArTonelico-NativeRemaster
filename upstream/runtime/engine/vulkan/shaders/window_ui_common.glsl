struct Draw {
    vec4 bounds; uint rgba; uint side; uint offset; uint height; vec4 uv;
};
layout(std140, set=0, binding=0) uniform Surface {
    vec2 physical; vec2 logical;
} surface;
layout(std430, set=0, binding=1) readonly buffer Draws { Draw draws[]; };

// FirstInstance: 12-bit draw index, 15-bit centered trim, Y-axis flag.
// Odd horizontal trim removes the extra pixel on the right.
vec3 aperture(uint instance, uint side) {
    uint trim = (instance >> 12u) & 32767u;
    float anchor = 1.0 - 0.5 * float((side >> 28u) & 3u);
    if ((instance & (1u << 27u)) != 0u) {
        float scale = (surface.physical.y - float(trim)) / surface.physical.y;
        return vec3(anchor * surface.physical.x * (1.0 - scale), float(trim / 2u), scale);
    }
    return vec3(float(trim / 2u) - anchor * float(trim), 0.0, 1.0);
}
