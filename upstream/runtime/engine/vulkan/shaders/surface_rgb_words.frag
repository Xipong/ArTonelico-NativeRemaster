#version 450
#extension GL_GOOGLE_include_directive : require
layout(std430, set=0, binding=1) readonly buffer RgbWords { uint pixels[]; };
vec4 read_rgb(ivec2 pixel, uint width) {
    return unpackUnorm4x8(pixels[pixel.y * width + pixel.x]);
}
#include "surface_rgb.glsl"
