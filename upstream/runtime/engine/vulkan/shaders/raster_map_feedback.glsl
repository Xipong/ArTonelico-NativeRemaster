#define AT1_MAP_FEEDBACK
#include "raster_shading.glsl"

vec4 map_feedback_color(uint b, ivec4 rgba, vec4 previous_color) {
    uvec4 previous=uvec4(roundEven(clamp(previous_color,vec4(0),vec4(1))*255.0));
    // The admitted extrapolated blend uses a byte framebuffer, clamping and
    // a single blend equation. Fully masked channels still keep their value.
    ivec3 rgb=clamp(native_blend_rgb(b,setups[b+7u],rgba.rgb,rgba.a,previous),ivec3(0),ivec3(255));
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
