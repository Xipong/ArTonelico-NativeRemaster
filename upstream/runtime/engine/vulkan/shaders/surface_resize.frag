#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0, binding=0) uniform texture2D source_color;
layout(location=0) out vec4 color;
layout(set=0, binding=1) uniform utexture2D source_integer;
layout(set=0, binding=2) uniform texture2D source_depth;
layout(location=1) out uint integer_depth;
#include "surface_resize.glsl"

void main() {
    color = texelFetch(source_color, source_pixel(gl_FragCoord.xy, chart.source), 0);
    ivec2 pixel = source_pixel(gl_FragCoord.xy, chart.depth);
    integer_depth = texelFetch(source_integer, pixel, 0).x;
    gl_FragDepth = clamp(texelFetch(source_depth, pixel, 0).x, 0.0, 1.0);
}
