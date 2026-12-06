#version 450
#extension GL_GOOGLE_include_directive : require
layout(std430, set=0, binding=1) readonly buffer RgbWords { uint pixels[]; };
uint rgb_word(ivec2 pixel, uint width) {
    return pixels[pixel.y * width + pixel.x];
}
vec4 read_rgb(ivec2 pixel, uint width) {
    return unpackUnorm4x8(rgb_word(pixel, width));
}
uvec3 read_rgb8(ivec2 pixel, uint width) {
    uint word = rgb_word(pixel, width);
    return uvec3(word, word >> 8u, word >> 16u) & uvec3(255u);
}
#include "surface_rgb.glsl"
