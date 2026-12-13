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
    uint mode=setups[setup+35u];
#ifdef AT1_CT24_DEPTH
    integer_depth=ct24_depth();
#endif
#if defined(AT1_CT24_DEPTH) && defined(AT1_CT24_LOCAL)
    // One integer numerator for both terms; depth is written even at As=0.
    if(mode==3u) output_color=vec4(ct24_blend_rgb(rgba.rgb*rgba.a,128,AT1_CT24_DEST_RGB),float(rgba.a)/255.0);
    else
#endif
    if(mode!=0u) output_color=ct24_source(rgba,mode);
    else output_color=ct24_over(rgba,AT1_CT24_DEST_RGB);
}
