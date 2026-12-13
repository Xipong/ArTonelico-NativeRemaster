#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#include "ct24_texture.glsl"
#ifdef AT1_CT24_LOCAL
layout(input_attachment_index=0,set=1,binding=6) uniform subpassInput current_color;
#else
layout(set=0,binding=7) uniform texture2D dst_tex;
#endif
#ifdef AT1_CT24_DEPTH
layout(location=1) out uint integer_depth;
#endif
#ifdef AT1_CT24_LOCAL
#define AT1_CT24_DEST_RGB subpassLoad(current_color).rgb
#else
#define AT1_CT24_DEST_RGB texelFetch(dst_tex,ivec2(gl_FragCoord.xy),0).rgb
#endif
void main() {
    ivec4 rgba=ct24_sprite_rgba();
#if defined(AT1_CT24_DEPTH) && !defined(AT1_CT24_LOCAL)
    integer_depth=ct24_depth();
    if(setups[setup+35u]==0u) output_color=ct24_over(rgba,AT1_CT24_DEST_RGB);
    else output_color=vec4(rgba)/255.0;
#else
    uint mode=setups[setup+35u];
#ifdef AT1_CT24_DEPTH
    integer_depth=ct24_depth();
#endif
    if(mode!=0u) output_color=ct24_source(rgba,mode);
    else output_color=ct24_over(rgba,AT1_CT24_DEST_RGB);
#endif
}
