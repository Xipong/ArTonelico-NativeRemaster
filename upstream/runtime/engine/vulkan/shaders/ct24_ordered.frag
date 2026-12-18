#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#extension GL_ARB_fragment_shader_interlock : require
#define AT1_CT24_ORDERED
#include "ct24_texture.glsl"
layout(pixel_interlock_ordered) in;
layout(early_fragment_tests) in;
layout(rgba8,set=1,binding=6) coherent uniform image2D current_color;
void main() {
    // Source filtering and all material-only arithmetic stay outside the
    // ordered section. The admitted CT24 sprites have no depth side effects.
    ivec4 rgba=ct24_sprite_rgba();
    uint mode=setups[setup+35u];
    ivec3 source_term;
    int destination_factor;
    if(mode==0u) {
        source_term=rgba.rgb*rgba.a;
        destination_factor=128-rgba.a;
    } else if(mode==3u) {
        // Match ct24_source's integer premultiply followed by additive
        // attachment blending, including its saturated source contribution.
        source_term=min((rgba.rgb*rgba.a)>>7,ivec3(255))*128;
        destination_factor=128;
    } else {
        source_term=rgba.rgb*128;
        destination_factor=0;
    }
    bool writes_color=rgba.a!=0 || mode==2u;
    ivec2 at=ivec2(gl_FragCoord.xy);
    beginInvocationInterlockARB();
    if(writes_color) {
        vec4 previous=imageLoad(current_color,at);
        vec3 rgb=ct24_blend_rgb(source_term,destination_factor,previous.rgb);
        imageStore(current_color,at,vec4(rgb,previous.a));
    }
    endInvocationInterlockARB();
}
