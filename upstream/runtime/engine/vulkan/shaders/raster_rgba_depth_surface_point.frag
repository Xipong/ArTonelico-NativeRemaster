#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#define AT1_NATIVE_SURFACE_LEVEL_ZERO 1
#define AT1_NATIVE_SURFACE_FIXED_POINT
#include "raster_shading.glsl"
layout(location=0) out vec4 result_color;
layout(location=1) out uint integer_depth;
void main() {
    RasterVertex frag=discrete_fragment(raster_fragment());
    Shaded shaded=shade(frag);
    result_color=color(frag,shaded);
    uint z=source_depth(frag);
    integer_depth=z;
}
