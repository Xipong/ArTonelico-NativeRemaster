#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0, binding=0) uniform texture2D source_color;
layout(location=0) out vec4 color;
#include "surface_resize.glsl"

void main() {
    color = texelFetch(source_color, source_pixel(gl_FragCoord.xy, chart.source), 0);
}
