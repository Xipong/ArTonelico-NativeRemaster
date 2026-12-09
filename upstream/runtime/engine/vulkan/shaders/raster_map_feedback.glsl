#define AT1_MAP_FEEDBACK
#include "raster_shading.glsl"

vec4 map_feedback_color(uint b, ivec4 rgba, vec4 previous_color) {
    uvec4 previous=uvec4(roundEven(clamp(previous_color,vec4(0),vec4(1))*255.0));
    // The admitted extrapolated blend uses a byte framebuffer, clamping and
    // a single blend equation. Fully masked channels still keep their value.
    uint modes=setups[b+7u];
    // compile_proven admits three extrapolated equations. They all subtract
    // source and destination and use either As or FIX (Ad in CT24 is 128
    // and therefore bounded). A selects the direction, D selects the addend.
    ivec3 dst=ivec3(previous.rgb);
    bool reverse=(modes&(1u<<12u))!=0u;
    ivec3 delta=reverse ? dst-rgba.rgb : rgba.rgb-dst;
    int factor=(modes&(2u<<16u))!=0u ? int(setups[b+9u]&255u) : rgba.a;
    ivec3 addend=reverse ? rgba.rgb : ((modes&(1u<<18u))!=0u ? dst : ivec3(0));
    ivec3 rgb=clamp(((delta*factor)>>7)+addend,ivec3(0),ivec3(255));
    uint stored_alpha=(uint(rgba.a)&255u) | (((setups[b]&F_FBA)!=0u) ? 128u : 0u);
    uint format=setups[b+3u]&15u;
    uvec4 value=native_byte_frame_merge(uvec4(rgb,stored_alpha),previous,setups[b+4u],format);
    float alpha=float(value.a)/255.0;
    if ((setups[b+40u]&1u)!=0u) alpha=float(min(rgba.a,128))/128.0;
    if (format==1u) alpha=float(previous.a)/255.0;
    return vec4(vec3(value.rgb)/255.0,alpha);
}

bool map_feedback_writes_depth(uint b, ivec4 rgba) {
    return uint(rgba.a)>=(setups[b+8u]&255u);
}
