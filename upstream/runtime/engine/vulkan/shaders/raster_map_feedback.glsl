#define AT1_MAP_FEEDBACK
#include "raster_shading.glsl"

struct MapFeedback {
    ivec3 source_term;
    int destination_factor;
    uint alpha;
    uvec4 preserve;
    bool writes_color;
};

MapFeedback prepare_map_feedback(uint b, ivec4 rgba) {
    // The admitted extrapolated blend uses a byte framebuffer, clamping and
    // a single blend equation. Fully masked channels still keep their value.
    uint modes=setups[b+7u];
    // compile_proven admits three extrapolated equations. They all subtract
    // source and destination and use either As or FIX (Ad in CT24 is 128
    // and therefore bounded). A selects the direction, D selects the addend.
    bool reverse=(modes&(1u<<12u))!=0u;
    int factor=(modes&(2u<<16u))!=0u ? int(setups[b+9u]&255u) : rgba.a;
    // Fold the integer addend into the numerator before the arithmetic
    // shift. This preserves floor for negative terms and moves every
    // source-only operation outside the pixel's critical section.
    ivec3 source_term=rgba.rgb*(reverse ? 128-factor : factor);
    int destination_factor=reverse ? factor : ((modes&(1u<<18u))!=0u ? 128-factor : -factor);
    uint stored_alpha=(uint(rgba.a)&255u) | (((setups[b]&F_FBA)!=0u) ? 128u : 0u);
    uint format=setups[b+3u]&15u;
    uint mask=setups[b+4u] | (format==1u ? 0xff000000u : 0u);
    uvec4 preserve=uvec4(mask&255u,(mask>>8u)&255u,(mask>>16u)&255u,mask>>24u);
    bool neutral=destination_factor==128 && all(equal(source_term,ivec3(0)));
    bool writes_color=preserve.a!=255u || (!neutral && (mask&0xffffffu)!=0xffffffu);
    return MapFeedback(source_term,destination_factor,stored_alpha,preserve,writes_color);
}

vec4 apply_map_feedback(MapFeedback blend, vec4 previous_color) {
    // Both ordered inputs are RGBA8 UNORM, so their components are finite
    // and already clamped. No destination work precedes the interlock.
#ifdef AT1_MAP_REPEAT_OVER
    // The certified CT24 repeat route writes all RGB channels and preserves
    // alpha. Keep that alpha directly, without generic packed masks or its
    // float-to-byte-to-float round trip in the critical section.
    ivec3 previous=ivec3(roundEven(previous_color.rgb*255.0));
    ivec3 rgb=clamp((blend.source_term+previous*blend.destination_factor)>>7,ivec3(0),ivec3(255));
    return vec4(vec3(rgb)/255.0,previous_color.a);
#else
    uvec4 previous=uvec4(roundEven(previous_color*255.0));
    ivec3 rgb=clamp((blend.source_term+ivec3(previous.rgb)*blend.destination_factor)>>7,ivec3(0),ivec3(255));
    uvec4 value=(uvec4(rgb,blend.alpha)&~blend.preserve)|(previous&blend.preserve);
    return vec4(value)/255.0;
#endif
}

vec4 map_feedback_color(uint b, ivec4 rgba, vec4 previous_color) {
    return apply_map_feedback(prepare_map_feedback(b,rgba),previous_color);
}

bool map_feedback_writes_depth(uint b, ivec4 rgba) {
    return uint(rgba.a)>=(setups[b+8u]&255u);
}
