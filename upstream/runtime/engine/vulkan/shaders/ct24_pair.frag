#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#include "ct24_texture.glsl"
layout(set=0,binding=7) uniform texture2D dst_tex;
void main() {
    ivec2 xy=point_cell(address());
    ivec4 tint=ivec4(sprite_color+0.001);
    ivec2 under_cell=clamp(xy,ivec2(0),textureSize(dst_tex,0)-1);
    ivec3 under=ivec3(roundEven(texelFetch(dst_tex,under_cell,0).rgb*255.0));
    ivec3 base=clamp((under*tint.rgb)>>7,ivec3(0),ivec3(255));
    ivec4 over=clamp((ivec4(decoded_tap(xy,0u,textureSize(decoded_tex,0)))*tint)>>7,ivec4(0),ivec4(255));
    ivec3 rgb=base+(((over.rgb-base)*over.a)>>7);
    output_color=vec4(vec3(clamp(rgb,ivec3(0),ivec3(255))),float(over.a))/255.0;
}
