#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0, binding=1) uniform texture2D source;
vec4 read_rgb(ivec2 pixel, uint width) {
    return texelFetch(source, pixel, 0);
}
#include "surface_rgb.glsl"
