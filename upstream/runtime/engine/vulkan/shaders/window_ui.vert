#version 450
#extension GL_GOOGLE_include_directive : require
#include "window_ui_common.glsl"

layout(location=0) flat out uint draw_index;

void main() {
    const vec2 corners[6] = vec2[6](vec2(0,0), vec2(1,0), vec2(0,1),
                                   vec2(0,1), vec2(1,0), vec2(1,1));
    uint instance = uint(gl_InstanceIndex);
    Draw d = draws[instance & 4095u];
    vec3 fit = aperture(instance, d.side);
    vec2 scale = surface.physical / surface.logical * fit.z;
    // Expand only the raster quad, not the fragment coverage.
    vec2 lo = floor(d.bounds.xy * scale + fit.xy);
    vec2 hi = ceil(d.bounds.zw * scale + fit.xy);
    vec2 p = mix(lo, hi, corners[gl_VertexIndex]) / surface.physical;
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
    draw_index = instance;
}
