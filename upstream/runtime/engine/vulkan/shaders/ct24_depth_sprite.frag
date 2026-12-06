#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#include "ct24_texture.glsl"
layout(set=0,binding=7) uniform texture2D dst_tex;
layout(location=1) out uint integer_depth;
void main() {
    ivec4 rgba=ct24_sprite_rgba();
    integer_depth=ct24_depth();
    if(setups[setup+51u]==0u)
        output_color=ct24_over(rgba,texelFetch(dst_tex,ivec2(gl_FragCoord.xy),0).rgb);
    else output_color=vec4(rgba)/255.0;
}
