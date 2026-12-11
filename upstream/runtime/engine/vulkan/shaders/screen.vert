#version 450
#extension GL_GOOGLE_include_directive : require
#include "raster_vertex_output.glsl"
#ifdef AT1_INTERLOCK_DEPTH
#include "screen_setup.glsl"
#else
layout(std140,set=0,binding=2) uniform ScreenView { vec4 view; };
#endif
#if defined(AT1_SCREEN_PERSPECTIVE)
layout(location=0) in uvec4 numerator;
layout(location=2) in uvec4 chart;
layout(location=6) in uvec2 colors;
layout(location=7) in uint weights;
#elif defined(AT1_SCREEN_MORPHED)
layout(location=0) in uvec4 endpoints;
layout(location=2) in uvec4 chart;
#else
layout(location=0) in vec2 position;
layout(location=2) in vec4 color;
#endif
layout(location=1) in float depth;
layout(location=3) in vec3 st;
layout(location=4) in float fog;
layout(location=5) in uint setup_index;

#ifdef AT1_SCREEN_PERSPECTIVE
// The weighted numerator has at most 48 bits. Keep the integer arithmetic
// exact without requiring shaderInt64 or shaderFloat64. A float estimate
// only selects a starting quotient; exact products certify the answer.
uvec2 effect_product(uint a,uint b) {
    uint high,low;
    umulExtended(a,b,high,low);
    return uvec2(low,high);
}
uvec2 effect_sum(uvec2 a,uvec2 b) {
    uint low=a.x+b.x;
    return uvec2(low,a.y+b.y+uint(low<a.x));
}
bool effect_less(uvec2 a,uvec2 b) {
    return a.y<b.y || (a.y==b.y && a.x<b.x);
}
uint effect_ratio(uint a,uint b,uint phase,uint divisor) {
    uvec2 n=effect_sum(effect_product(a,65536u-phase),effect_product(b,phase));
    uint q=uint(clamp((float(n.y)*4294967296.0+float(n.x))/float(divisor),0.0,65535.0));
    if(q>0u && effect_less(n,effect_product(q,divisor)))--q;
    else if(q<65535u && !effect_less(n,effect_product(q+1u,divisor)))++q;
    if(!effect_less(n,effect_product(q,divisor)) &&
       (q==65535u || effect_less(n,effect_product(q+1u,divisor))))return q;
    // The correction above normally suffices. The bounded integer
    // search also makes the result independent of division precision.
    uint lo=0u,hi=65536u;
    for(uint i=0u;i<16u;++i) {
        uint middle=(lo+hi)>>1u;
        if(effect_less(n,effect_product(middle,divisor)))hi=middle;
        else lo=middle;
    }
    return lo;
}
#endif

void screen_vertex(float clip_z, uint shape) {
#if defined(AT1_SCREEN_PERSPECTIVE) || defined(AT1_SCREEN_MORPHED)
    // The Q16 phase is certified against the selected homogeneous sample.
    // Unsigned weighted sums of 16-bit coordinates cannot overflow.
    uint phase=uint(gl_InstanceIndex);
    uint weight_a=65536u-phase;
#ifdef AT1_SCREEN_PERSPECTIVE
    uint divisor=(weights&65535u)*weight_a+(weights>>16u)*phase;
    uvec2 xy=uvec2(effect_ratio(numerator.x,numerator.z,phase,divisor),
                   effect_ratio(numerator.y,numerator.w,phase,divisor));
    uvec2 color_keys=colors;
#else
    uvec2 a=uvec2(endpoints.x&65535u,endpoints.x>>16u);
    uvec2 b=uvec2(endpoints.y&65535u,endpoints.y>>16u);
    uvec2 xy=(a*weight_a+b*phase)>>16u;
    uvec2 color_keys=endpoints.zw;
#endif
    ivec2 logical=ivec2((int(xy.x)-int(chart.x))*int(chart.z)+int(chart.w),
                        (int(xy.y)-int(chart.y))*4);
    precise vec2 position=vec2(logical)*(1.0/64.0);
    precise vec2 p=position/view.xy;
    uvec4 shifts=uvec4(0,8,16,24);
    uvec4 ca=(uvec4(color_keys.x)>>shifts)&uvec4(255);
    uvec4 cb=(uvec4(color_keys.y)>>shifts)&uvec4(255);
    vec4 color=vec4((ca*weight_a+cb*phase+uvec4(32768))>>16u);
#elif defined(AT1_SCREEN_TRANSLATED)
    // Direct draw firstInstance is a compact, exact translation receipt.
    // The CPU proved this addition matches the selected raster coordinates.
    uint encoded_shift=uint(gl_InstanceIndex);
    ivec2 units=ivec2(int(encoded_shift&32767u),int((encoded_shift>>15u)&32767u))-ivec2(16384);
    precise vec2 shifted=position+vec2(units)*(1.0/64.0);
    precise vec2 p=shifted/view.xy;
#else
    precise vec2 p=position/view.xy;
#endif
    RasterVertex v=RasterVertex(vec4(p.x*2.0-1.0,1.0-p.y*2.0,clip_z,1.0),
        color,st,fog,setup_index,depth,shape,0u,vec4(0.0),vec4(0.0),
        vec4(0.0),vec4(0.0),vec4(0.0),vec4(0.0),vec4(0.0));
    emit_raster_vertex(v);
}
void main() {
#ifdef AT1_INTERLOCK_DEPTH
    uint b=setup_base(setup_index);
    uint maximum=setups[b+23u];
    // A flat source ignores the interpolated delta entirely. A sloped
    // source keeps its full clamp bound rather than assuming that a vertex
    // value bounds every covered raster sample.
    if(setups[b+49u]==0u) maximum=min(maximum,setups[b+48u]);
    precise float clip_z=min(1.0,(float(maximum)+32.0)*(1.0/16777216.0));
    screen_vertex(clip_z,0u);
#elif defined(AT1_SCREEN_FIELD)
    screen_vertex(0.5,uint(gl_InstanceIndex));
#elif defined(AT1_SCREEN_DEPTH)
    screen_vertex(0.5,0u);
#else
    screen_vertex(depth,0u);
#endif
}
