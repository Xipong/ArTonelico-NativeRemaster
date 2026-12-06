#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0, binding=1) uniform texture2D source;
uvec3 read_rgb(ivec2 pixel, int width) {
    return uvec3(round(texelFetch(source, pixel, 0).rgb * 255.0));
}
#include "surface_rgb.glsl"
void main() {
    if (image.w == 0u) {
        render_rgb();
    } else {
        vec2 dest = gl_FragCoord.xy / vec2(chart.xy);
        float x = (dest.x - 0.5) * (uintBitsToFloat(chart.z) / uintBitsToFloat(chart.w)) + 0.5;
        ivec2 size = textureSize(source, 0);
        ivec2 pixel = clamp(ivec2(floor(vec2(x, dest.y) * vec2(size))), ivec2(0), size - ivec2(1));
        color = texelFetch(source, pixel, 0);
    }
}
