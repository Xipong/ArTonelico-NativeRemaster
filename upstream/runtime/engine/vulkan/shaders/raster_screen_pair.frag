#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#define AT1_SCREEN_PAIR
layout(input_attachment_index=0,set=1,binding=0) uniform subpassInput current_color;
layout(input_attachment_index=1,set=1,binding=1) uniform usubpassInput current_depth;
#include "raster_shading.glsl"
layout(location=0) out vec4 result_color;
layout(location=1) out uint integer_depth;
void main() {
    RasterVertex frag = discrete_fragment(raster_fragment());
    result_color = shade_screen(frag,true,subpassLoad(current_color)).color;
    integer_depth = source_depth(frag);
#ifdef AT1_WRITE_D32
    gl_FragDepth = sample_depth(integer_depth);
#endif
}
