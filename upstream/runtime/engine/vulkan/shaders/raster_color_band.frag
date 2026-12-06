#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#define AT1_CAPTURED_BAND_ONLY true
#include "raster_shading.glsl"
layout(location=0) out vec4 result_color;
void main() { RasterVertex frag=discrete_fragment(raster_fragment()); result_color=color(frag,shade(frag)); }
