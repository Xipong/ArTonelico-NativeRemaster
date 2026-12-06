#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#define AT1_STOCK_LEVEL_ZERO true
#include "raster_shading.glsl"
layout(input_attachment_index=0,set=1,binding=6) uniform subpassInput current_color;
layout(location=0) out vec4 result_color;
void main() { RasterVertex frag=discrete_fragment(raster_fragment()); result_color=color(frag,shade_screen(frag,true,subpassLoad(current_color))); }
