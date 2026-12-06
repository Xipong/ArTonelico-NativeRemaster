#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#include "ct24_texture.glsl"
layout(input_attachment_index=0,set=1,binding=6) uniform subpassInput current_color;
layout(location=1) out uint integer_depth;
void main() {
    ivec4 rgba=ct24_sprite_rgba();
    uint mode=setups[setup+51u];
    integer_depth=ct24_depth();
    if(mode!=0u) output_color=ct24_source(rgba,mode);
    else output_color=ct24_over(rgba,subpassLoad(current_color).rgb);
}
