#version 450
#extension GL_EXT_samplerless_texture_functions : require
#ifndef AT1_RESIZE_DEPTH_ONLY
layout(set=0, binding=0) uniform texture2D source_color;
layout(location=0) out vec4 color;
#endif
#ifndef AT1_RESIZE_COLOR_ONLY
layout(set=0, binding=1) uniform utexture2D source_integer;
layout(set=0, binding=2) uniform texture2D source_depth;
#ifdef AT1_RESIZE_DEPTH_ONLY
layout(location=0) out uint integer_depth;
#else
layout(location=1) out uint integer_depth;
#endif
#endif
layout(std140, set=0, binding=3) uniform Charts {
    vec4 source; vec4 destination; vec4 depth;
} chart;

ivec2 source_pixel(vec2 position, vec4 plane) {
    vec2 destination = position / chart.destination.xy;
    float canonical = (destination.x - 0.5 * (1.0 - chart.destination.z)) / chart.destination.z;
    vec2 source = vec2(plane.z * canonical + 0.5 * (1.0 - plane.z), destination.y);
    return clamp(ivec2(floor(source * plane.xy)), ivec2(0), ivec2(plane.xy) - ivec2(1));
}

void main() {
#ifndef AT1_RESIZE_DEPTH_ONLY
    color = texelFetch(source_color, source_pixel(gl_FragCoord.xy, chart.source), 0);
#endif
#ifndef AT1_RESIZE_COLOR_ONLY
    ivec2 pixel = source_pixel(gl_FragCoord.xy, chart.depth);
    integer_depth = texelFetch(source_integer, pixel, 0).x;
    gl_FragDepth = clamp(texelFetch(source_depth, pixel, 0).x, 0.0, 1.0);
#endif
}
