#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#include "ct24_input.glsl"
layout(set=0,binding=6) uniform texture2D src_tex;
float scene_x_scale(uint projection) {
    return projection==0u?1.0:projection==1u?0.75:uintBitsToFloat(projection);
}
vec2 filter_center(vec2 uv) {
    vec2 logical=vec2(setups[setup+44u],setups[setup+45u]);
    vec2 position=uv/logical;
    if(setups[setup+46u]!=0u) {
        float xs=scene_x_scale(setups[setup+46u]);
        position.x=position.x*xs+0.5*(1.0-xs);
    }
    return position*vec2(textureSize(src_tex,0))-0.5;
}
void main() {
    if((setups[setup+41u]&8u)!=0u) {
        output_color=texelFetch(src_tex,ivec2(gl_FragCoord.xy),0);
        return;
    }
    ivec2 size=textureSize(src_tex,0);
    vec2 center=filter_center(fixed_uv/16.0);
    ivec2 cell=ivec2(floor(center));
    vec2 f=center-vec2(cell);
    ivec2 lo=clamp(cell,ivec2(0),size-1),hi=clamp(cell+1,ivec2(0),size-1);
    vec3 a=roundEven(texelFetch(src_tex,lo,0).rgb*255.0);
    vec3 c=roundEven(texelFetch(src_tex,ivec2(lo.x,hi.y),0).rgb*255.0);
    vec3 top=a+(roundEven(texelFetch(src_tex,ivec2(hi.x,lo.y),0).rgb*255.0)-a)*f.x;
    vec3 bottom=c+(roundEven(texelFetch(src_tex,hi,0).rgb*255.0)-c)*f.x;
    output_color=vec4(floor(clamp(top+(bottom-top)*f.y+0.5,vec3(0),vec3(255)))/255.0,1.0);
}
