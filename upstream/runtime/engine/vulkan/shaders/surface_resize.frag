#version 450
#extension GL_EXT_samplerless_texture_functions : require
#ifndef AT1_RESIZE_DEPTH_ONLY
layout(set=0, binding=0) uniform texture2D source_color;
layout(location=0) out vec4 color;
#endif
#ifndef AT1_RESIZE_COLOR_ONLY
#ifndef AT1_RASTER_DEPTH
layout(set=0, binding=1) uniform utexture2D source_integer;
#endif
layout(set=0, binding=2) uniform texture2D source_depth;
#ifndef AT1_RASTER_DEPTH
#ifdef AT1_RESIZE_DEPTH_ONLY
layout(location=0) out uint integer_depth;
#else
layout(location=1) out uint integer_depth;
#endif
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

#ifdef AT1_RASTER_DEPTH
// A scene owner can change the logical height of a bank, e.g. a 224-row
// field becomes a 448-row camera. Preserve overlapping *rows* in that
// case, not the normalized view of the old field. The logical pitch is
// unchanged. Both depth and colour must use the same sample center.
ivec2 center(ivec2 p, ivec2 from, ivec2 to) {
    return ((2*p+1)*to)/(2*from);
}
void main() {
    ivec2 pixel;
    if (chart.source.w == chart.destination.w) {
        pixel = center(ivec2(gl_FragCoord.xy), ivec2(chart.destination.xy), ivec2(chart.source.xy));
    } else {
        ivec2 logical = center(ivec2(gl_FragCoord.xy), ivec2(chart.destination.xy), ivec2(chart.depth.xy));
        if (logical.y >= int(chart.source.w)) {
            color = vec4(0.0);
            gl_FragDepth = 0.0;
            return;
        }
        pixel = center(logical, ivec2(chart.depth.x, chart.source.w), ivec2(chart.source.xy));
    }
    color = texelFetch(source_color, pixel, 0);
    gl_FragDepth = clamp(texelFetch(source_depth, pixel, 0).x, 0.0, 1.0);
}
#else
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
#endif
