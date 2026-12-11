#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_spirv_intrinsics : require
#extension GL_EXT_shader_explicit_arithmetic_types_int64 : require
// Correctly rounded FP32 adds/products, with no contraction. The host
// interval certificate excludes nonnormal nonzero arithmetic operands.
spirv_execution_mode(extensions=["SPV_KHR_float_controls"], capabilities=[4467], 4462, 32);
#include "raster_vertex_output.glsl"
struct EffectCameraUniform { mat4 projector; vec4 sample_time; };
layout(std430,set=0,binding=1) readonly buffer EffectProjectors { EffectCameraUniform projectors[]; };
layout(std140,set=0,binding=2) uniform ScreenView { vec4 view; };
layout(location=0) in vec4 local_from;
layout(location=1) in uvec4 chart; // origin XY, X scale units, wide bias
layout(location=2) in uvec2 colors;
layout(location=3) in vec3 st0;
layout(location=4) in uint fog_keys;
layout(location=5) in uint setup_index;
layout(location=6) in uint mode;
layout(location=7) in vec4 local_to;
layout(location=8) in vec3 st1;

// Same operation sequence as effect_lerp on the host. The interval
// certificate excludes overflow and subnormal nonzero intermediates.
float effect_lerp(float a,float b,float t) {
    if(t==0.0)return a;
    if(t==1.0)return b;
    if((a<=0.0 && b>=0.0)||(a>=0.0 && b<=0.0)) {
        precise float right=t*b;
        precise float left=(1.0-t)*a;
        precise float sum=right+left;
        return sum;
    }
    precise float delta=b-a;
    precise float value=a+t*delta;
    return b>a ? min(b,value) : max(b,value);
}
uint round_unsigned(float value) {
    uint whole=uint(value);
    return whole+uint(value-float(whole)>=0.5);
}

// Reconstruct the exact legacy binary64 reciprocal without using FP64.
// Split 2^76 into two integer divisions and round its 53-bit significand.
uint64_t reciprocal_significand(uint mantissa) {
    uint64_t denominator=uint64_t(mantissa),numerator=uint64_t(1)<<52u;
    uint64_t tail=(numerator%denominator)<<24u;
    uint64_t q=((numerator/denominator)<<24u)+tail/denominator;
    uint64_t rem=tail%denominator;
    if(rem*uint64_t(2)>denominator ||
       (rem*uint64_t(2)==denominator && (q&uint64_t(1))!=uint64_t(0)))++q;
    return q;
}

// Multiply the 24-bit input by the shared reciprocal. Emulate the
// binary64 product rounding in two limbs before truncating to GS codes.
uint ratio_code(float x,uint w_bits,uint64_t reciprocal,uint fraction) {
    uint a=floatBitsToUint(abs(x));
    if(a==0u)return 0u;
    uint mx=(a&0x7fffffu)|0x800000u,mw=(w_bits&0x7fffffu)|0x800000u;
    int scale=int(a>>23u)-int(w_bits>>23u)+int(fraction);
    if(mw==0x800000u) {
        int shift=scale-23;
        if(shift<=-32)return 0u;
        return shift<0 ? mx>>uint(-shift) : mx<<uint(shift);
    }
    uint64_t bottom=(reciprocal&uint64_t(0xffffffffu))*uint64_t(mx);
    uint64_t top=(reciprocal>>32u)*uint64_t(mx);
    uint64_t low=bottom+(top<<32u),high=(top>>32u)+uint64_t(low<bottom ? 1u : 0u);
    uint drop=high>=uint64_t(4096) ? 24u : 23u;
    uint64_t sig=(low>>drop)|(high<<(64u-drop));
    uint64_t rem=low&((uint64_t(1)<<drop)-uint64_t(1)),halfway=uint64_t(1)<<(drop-1u);
    if(rem>halfway || (rem==halfway && (sig&uint64_t(1))!=uint64_t(0)))++sig;
    int shift=scale-76+int(drop);
    if(shift<=-64)return 0u;
    return uint(shift<0 ? sig>>uint(-shift) : sig<<uint(shift));
}

void main() {
    EffectCameraUniform camera_sample=projectors[uint(gl_InstanceIndex)];
    mat4 m=camera_sample.projector;
    float phase=camera_sample.sample_time.x;
    vec4 local_point=vec4(effect_lerp(local_from.x,local_to.x,phase),effect_lerp(local_from.y,local_to.y,phase),
                         effect_lerp(local_from.z,local_to.z,phase),effect_lerp(local_from.w,local_to.w,phase));
    uint depth_mode=mode&3u;
    precise vec4 clip=m[0]*local_point.x;
    clip=clip+m[1]*local_point.y;
    clip=clip+m[2]*local_point.z;
    clip=clip+m[3]*local_point.w;
    uint w_bits=floatBitsToUint(clip.w),mantissa=(w_bits&0x7fffffu)|0x800000u;
    uint64_t reciprocal=mantissa==0x800000u ? uint64_t(0) : reciprocal_significand(mantissa);
    uvec2 xy=uvec2(ratio_code(clip.x,w_bits,reciprocal,4u),ratio_code(clip.y,w_bits,reciprocal,4u));
    uint z=ratio_code(clip.z,w_bits,reciprocal,depth_mode==2u ? 4u : 0u);
    if(clip.z<0.0)z=0u-z;
    if(depth_mode==2u)z>>=4u;
    if(depth_mode!=0u)z&=0xffffffu;
    ivec2 logical=ivec2((int(xy.x)-int(chart.x))*int(chart.z)+int(chart.w),
                        (int(xy.y)-int(chart.y))*4);
    precise vec2 position=vec2(logical)*(1.0/64.0);
    precise vec2 p=position/view.xy;
    float depth=float(min(z,0xffffffu))*(1.0/16777216.0);
    vec4 color;
    for(uint i=0u;i<4u;++i)
        color[i]=float(round_unsigned(effect_lerp(float((colors.x>>(8u*i))&255u),
                                                float((colors.y>>(8u*i))&255u),phase)));
    vec3 st=vec3(effect_lerp(st0.x,st1.x,phase),effect_lerp(st0.y,st1.y,phase),effect_lerp(st0.z,st1.z,phase));
    if((mode&4u)!=0u)st=vec3(float(round_unsigned(st.x)),float(round_unsigned(st.y)),1.0);
    float fog=float(round_unsigned(effect_lerp(float(fog_keys&255u),float(fog_keys>>8u),phase)));
    RasterVertex v=RasterVertex(vec4(p.x*2.0-1.0,1.0-p.y*2.0,depth,1.0),
        color,st,fog,setup_index,depth,0u,0u,vec4(0.0),vec4(0.0),
        vec4(0.0),vec4(0.0),vec4(0.0),vec4(0.0),vec4(0.0));
    emit_raster_vertex(v);
}
