#version 450
#extension GL_GOOGLE_include_directive : require
#include "material_vertex.glsl"
layout(std140,set=2,binding=0) uniform SpriteState {
    vec4 x; vec4 y; vec4 uv; vec4 tint; vec4 chart; vec4 params;
    ivec4 axis; vec4 wave; vec4 box; mat4 clip;
} sprite;

// Source EE/VU arithmetic intentionally retains exact integer mantissa and
// truncation behavior, not an API-induced approximation.
float ee_add(float a, float b) {
    uint wa=floatBitsToUint(a);uint wb=floatBitsToUint(b);
    int ea=int((wa>>23u)&255u);int eb=int((wb>>23u)&255u);
    uint ma=(ea!=0 ? (wa&0x7fffffu)|0x800000u : 0u);
    uint mb=(eb!=0 ? (wb&0x7fffffu)|0x800000u : 0u);
    if(mb==0u) { return (ma!=0u ? a : uintBitsToFloat((wa&wb)&0x80000000u)); }
    if(ma==0u) { return b; }
    if(eb>ea || (eb==ea && mb>ma)) {
        uint tw=wa;wa=wb;wb=tw;int te=ea;ea=eb;eb=te;uint tm=ma;ma=mb;mb=tm;
    }
    int difference=ea-eb;
    ma=ma<<1u;
    mb=(difference>25 ? 0u : (mb<<1u)>>uint(min(difference,31)));
    if(((wa^wb)&0x80000000u)!=0u) {
        ma=ma-mb;if(ma==0u) { return 0.0; }
        uint shift=24u-uint(findMSB(ma));ma=ma<<shift;ea=ea-int(shift);
    } else {
        ma=ma+mb;if((ma&0x2000000u)!=0u) { ma=ma>>1u;ea=ea+1; }
    }
    uint sign=wa&0x80000000u;
    if(ea<=0) { return uintBitsToFloat(sign); }
    if(ea>255) { return uintBitsToFloat(sign|0x7fffffffu); }
    return uintBitsToFloat(sign|(uint(ea)<<23u)|((ma>>1u)&0x7fffffu));
}
// EE multiplication truncates a 24-bit mantissa product and retains the
// source multiplier's Booth correction; ordinary IEEE multiplication cannot
// reproduce integer wave offsets near a truncation boundary.
float source_mul(float a, float b, bool booth) {
    uint wa=floatBitsToUint(a);uint wb=floatBitsToUint(b);
    uint ea=(wa>>23u)&255u;uint eb=(wb>>23u)&255u;
    uint sign=(wa^wb)&0x80000000u;
    if(ea==0u || eb==0u) { return uintBitsToFloat(sign); }
    uint ma=(wa&0x7fffffu)|0x800000u;uint mb=(wb&0x7fffffu)|0x800000u;
    uint low=(ma&65535u)*(mb&65535u);
    uint middle=(ma>>16u)*(mb&65535u)+(ma&65535u)*(mb>>16u);
    uint lo=low+(middle<<16u);
    uint hi=(ma>>16u)*(mb>>16u)+(middle>>16u)+(lo<low ? 1u : 0u);
    uint correction=(booth ? (mb>>1u)&1u : 0u);hi-=(lo<correction ? 1u : 0u);lo-=correction;
    bool large=(hi&0x8000u)!=0u;uint shift=(large ? 24u : 23u);
    uint mantissa=(lo>>shift)|(hi<<(32u-shift));
    int exponent=int(ea)+int(eb)-127+(large ? 1 : 0);
    if(exponent<=0) { return uintBitsToFloat(sign); }
    if(exponent>255) { return uintBitsToFloat(sign|0x7fffffffu); }
    return uintBitsToFloat(sign|(uint(exponent)<<23u)|(mantissa&0x7fffffu));
}
float ee_mul(float a, float b) { return source_mul(a,b,true); }
float vu_mul(float a, float b) { return source_mul(a,b,false); }
vec4 vu_product(mat4 a, vec4 b) {
    vec4 result=vec4(0.0);
    for(uint row=0u;row<4u;row++) {
        float value=vu_mul(a[0][row],b.x);
        value=ee_add(value,vu_mul(a[1][row],b.y));
        value=ee_add(value,vu_mul(a[2][row],b.z));
        result[row]=ee_add(value,vu_mul(a[3][row],b.w));
    }
    return result;
}
float vu_reciprocal(float value) {
    uint raw=floatBitsToUint(value);uint sign=raw&0x80000000u;uint exponent=(raw>>23u)&255u;
    if(exponent==0u) { return uintBitsToFloat(sign|0x7fffffffu); }
    uint divisor=(raw&0x7fffffu)|0x800000u;
    if(divisor==0x800000u) { return uintBitsToFloat(sign|((254u-exponent)<<23u)); }
    // 2^47 / a 24-bit mantissa, with exact truncation. The integer remainder
    // remains below 2^25, so the source reciprocal needs no f64 extension.
    uint remainder=0x800000u;uint quotient=0u;
    for(uint i=0u;i<24u;i++) {
        remainder=remainder<<1u;quotient=quotient<<1u;
        if(remainder>=divisor) { remainder-=divisor;quotient|=1u; }
    }
    int e=253-int(exponent);
    if(e<=0) { return uintBitsToFloat(sign); }
    return uintBitsToFloat(sign|(uint(e)<<23u)|(quotient&0x7fffffu));
}
vec3 sprite_screen(vec4 point) {
    float q=vu_reciprocal(point.w);
    return trunc(vec3(vu_mul(point.x,q)*16.0,vu_mul(point.y,q)*16.0,vu_mul(point.z,q)));
}
float signed_coefficient(float value, bool positive) {
    return uintBitsToFloat(floatBitsToUint(value)^(positive ? 0u : 0x80000000u));
}
vec2 sprite_local(vec2 corner) {
    // Only the interior of a compatible axis-aligned translation uses this
    // mode. The same unit quad and UVs are retained; all source modes below
    // continue to reproduce the original integer corner arithmetic.
    if(sprite.params.w==-1.0) {
        vec2 signs=mix(vec2(-1.0),vec2(1.0),greaterThan(corner,vec2(0.0)));
        return vec2(sprite.x.x,sprite.y.x)+vec2(sprite.x.y,sprite.y.z)*signs;
    }
    if(sprite.params.w==0.0) {
        ivec2 signs=mix(ivec2(-1),ivec2(1),greaterThan(corner,vec2(0.0)));
        return vec2(sprite.axis.xy+sprite.axis.zw*signs);
    }
    float x=ee_add(ee_add(sprite.x.x,signed_coefficient(sprite.x.y,corner.x>0.0)),
        signed_coefficient(sprite.x.z,corner.y>0.0));
    float y=ee_add(ee_add(sprite.y.x,signed_coefficient(sprite.y.y,corner.x>0.0)),
        signed_coefficient(sprite.y.z,corner.y>0.0));
    return (sprite.params.w==1.0 || sprite.y.w==1.0 ? trunc(vec2(x,y)) : vec2(x,y));
}
vec4 sprite_clip(vec2 point) {
    return vu_product(sprite.clip,vec4(point,sprite.x.w,1.0));
}
vec4 wave_diagonal(uint band) {
    float angle=ee_add(sprite.wave.x,ee_mul(float(int(band)-128),sprite.wave.y));
    float pi=3.141592025756836;
    if(angle>=pi) { angle=ee_add(angle,-2.0*pi); }
    else if(angle< -pi) { angle=ee_add(angle,2.0*pi); }
    float offset=trunc(ee_mul(sprite.wave.z,sin(angle)));
    bool horizontal=sprite.params.w==7.0 || sprite.params.w==9.0;
    vec2 a=sprite.box.xy+(horizontal ? vec2(offset,float(band)) : vec2(float(band),offset));
    vec2 b=a+(horizontal ? vec2(sprite.box.z,1.0) : vec2(1.0,sprite.box.w));
    return vec4(a,b);
}
void main() {
    // Every resident draw starts at vertex 0 and uses this same triangle list.
    const vec2 corners[6] = vec2[6](vec2(0,0), vec2(1,0), vec2(0,1),
                                   vec2(1,0), vec2(1,1), vec2(0,1));
    vec2 uv = corners[gl_VertexIndex];
    vec2 corner = uv * 2.0 - 1.0;
    uint instance = uint(gl_InstanceIndex);
    if(sprite.params.w==10.0) {
        emit_vertex(vec4(corner.x,-corner.y,0.0,1.0),uv,sprite.tint,instance); return;
    }
    bool wave=sprite.params.w>=6.0;
    vec2 point=sprite_local(corner);
    vec2 texcoord=sprite.uv.xy+uv*sprite.uv.zw;
    uint alpha_test=instance;
    vec4 diagonal=vec4(0.0);
    if(wave) {
        diagonal=wave_diagonal(instance);
        point=mix(diagonal.xy,diagonal.zw,greaterThan(corner,vec2(0.0)));
        bool horizontal=sprite.params.w==7.0 || sprite.params.w==9.0;
        float start=float(instance*256u/uint(sprite.wave.w))/256.0+0.001953125;
        texcoord=(horizontal ? vec2(uv.x+0.001953125,start+uv.y/256.0) : vec2(start+uv.x/256.0,uv.y+0.001953125));
        alpha_test=uint(sprite.axis.x);
    }
    vec4 position=vec4((point.x-sprite.chart.x-sprite.chart.z)*sprite.params.x/sprite.chart.z,
        (sprite.chart.w-(point.y-sprite.chart.y))/sprite.chart.w,sprite.params.z,1.0);
    if(sprite.params.w>=2.0) {
        bool visible=true;
        vec3 screen=vec3(0.0);
        if(wave || sprite.params.w==3.0 || sprite.params.w==5.0) {
            vec2 a=sprite_local(vec2(-1.0));vec2 b=sprite_local(vec2(1.0));
            if(wave) { a=diagonal.xy;b=diagonal.zw; }
            vec4 pa=sprite_clip(a);vec4 pb=sprite_clip(b);
            vec3 sa=sprite_screen(pa);vec3 sb=sprite_screen(pb);
            screen=vec3((corner.x>0.0 ? sb.x : sa.x),(corner.y>0.0 ? sb.y : sa.y),sb.z);
            visible=pa.w>0.0 && pb.w>0.0;
        } else {
            vec4 source=sprite_clip(point);
            visible=source.w>0.0;screen=sprite_screen(source);
        }
        position=vec4((screen.x-sprite.chart.x-sprite.chart.z)*sprite.params.x/sprite.chart.z,
            (sprite.chart.w-(screen.y-sprite.chart.y))/sprite.chart.w,screen.z*sprite.params.y,1.0);
        if(!visible) { position=vec4(2.0,2.0,2.0,1.0); }
    }
    emit_vertex(position,texcoord,sprite.tint,alpha_test);
}

