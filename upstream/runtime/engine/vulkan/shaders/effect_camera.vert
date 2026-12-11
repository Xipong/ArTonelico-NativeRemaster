#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_spirv_intrinsics : require
#extension GL_EXT_shader_explicit_arithmetic_types_int64 : require
// Correctly rounded FP32 adds/products, with no contraction. The host
// interval certificate excludes nonnormal nonzero arithmetic operands.
spirv_execution_mode(capabilities=[4467], 4462, 32);
#include "raster_vertex_output.glsl"
layout(std430,set=0,binding=1) readonly buffer EffectProjectors { mat4 projectors[]; };
layout(std140,set=0,binding=2) uniform ScreenView { vec4 view; };
layout(location=0) in vec4 local_point;
layout(location=1) in uvec4 chart; // origin XY, X scale units, wide bias
layout(location=2) in vec4 color;
layout(location=3) in vec3 st;
layout(location=4) in float fog;
layout(location=5) in uint setup_index;
layout(location=6) in uint depth_mode;

// Reproduce trunc(double(x) * (1.0/double(w)) * (1<<fraction)).
// The positive magnitude is certified to fit a signed 32-bit code.
uint ratio_code(float x,float w,uint fraction) {
    uint a=floatBitsToUint(abs(x)),b=floatBitsToUint(w);
    if(a==0u)return 0u;
    int shift=int(a>>23u)-int(b>>23u)+int(fraction);
    if(shift<0)return 0u;
    uint mx=(a&0x7fffffu)|0x800000u,mw=(b&0x7fffffu)|0x800000u;
    uint64_t numerator=uint64_t(mx)<<uint(shift);
    uint q=uint(numerator/uint64_t(mw));
    if(q!=0u && numerator%uint64_t(mw)==uint64_t(0)) {
        uint64_t rem=(((uint64_t(1)<<52u)%uint64_t(mw))<<24u)%uint64_t(mw);
        uint exponent=uint(findMSB(q));
        uint64_t halfway=uint64_t(1)<<(exponent+((q&(q-1u))!=0u ? 23u : 22u));
        if(rem*uint64_t(2)<uint64_t(mw) && uint64_t(q)*rem>halfway)--q;
    }
    return q;
}

void main() {
    mat4 m=projectors[uint(gl_InstanceIndex)];
    precise vec4 clip=m[0]*local_point.x;
    clip=clip+m[1]*local_point.y;
    clip=clip+m[2]*local_point.z;
    clip=clip+m[3]*local_point.w;
    uvec2 xy=uvec2(ratio_code(clip.x,clip.w,4u),ratio_code(clip.y,clip.w,4u));
    uint z=ratio_code(clip.z,clip.w,depth_mode==2u ? 4u : 0u);
    if(clip.z<0.0)z=0u-z;
    if(depth_mode==2u)z>>=4u;
    if(depth_mode!=0u)z&=0xffffffu;
    ivec2 logical=ivec2((int(xy.x)-int(chart.x))*int(chart.z)+int(chart.w),
                        (int(xy.y)-int(chart.y))*4);
    precise vec2 position=vec2(logical)*(1.0/64.0);
    precise vec2 p=position/view.xy;
    float depth=float(min(z,0xffffffu))*(1.0/16777216.0);
    RasterVertex v=RasterVertex(vec4(p.x*2.0-1.0,1.0-p.y*2.0,depth,1.0),
        color,st,fog,setup_index,depth,0u,0u,vec4(0.0),vec4(0.0),
        vec4(0.0),vec4(0.0),vec4(0.0),vec4(0.0),vec4(0.0));
    emit_raster_vertex(v);
}
