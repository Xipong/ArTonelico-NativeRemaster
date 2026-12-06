#version 450
#extension GL_GOOGLE_include_directive : require
layout(std430, set=0, binding=1) readonly buffer RgbWords { uint pixels[]; };
uvec3 read_rgb(ivec2 pixel, int width) {
    uint value = pixels[pixel.y * width + pixel.x];
    return uvec3(value, value >> 8u, value >> 16u) & uvec3(255u);
}
#include "surface_rgb.glsl"
void main() { render_rgb(); }
