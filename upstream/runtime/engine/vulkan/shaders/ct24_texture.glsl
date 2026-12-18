#include "ct24_input.glsl"
layout(set=0,binding=4) uniform texture2D decoded_tex;
layout(set=0,binding=5) uniform sampler decoded_sampler;
int projected_sprite_cell_x(int sample_x, int width, uint xform, uint projection) {
    float placement = xform == 1u ? 0.0 : uintBitsToFloat(xform);
    float target_x = float(sample_x - width) * view.x / (2.0 * float(width)) - placement;
    return int(floor(target_x / uintBitsToFloat(projection) + 0.5 * view.x));
}
#include "indexed_sprite_cell.glsl"
#define AT1_DECODED_PRECISION
#include "decoded_texture.glsl"
#undef AT1_DECODED_PRECISION
struct SpriteAddress {
    uint source;
    ivec2 size;
    uvec2 mode,mn,mx;
    vec2 uv;
};
SpriteAddress address() {
    uint source=setups[setup+25u],descriptor=setups[setup+15u],wrap=setups[setup+7u]>>24u;
    uvec2 region=uvec2(setups[setup+18u],setups[setup+19u]);
    vec2 uv=fixed_uv/16.0;
    if((source&32u)!=0u) {
        uvec2 bound=uvec2(setups[setup+26u],setups[setup+27u]);
        uv=clamp(uv,vec2(bound&65535u)+0.5,vec2(bound>>16u)+0.5);
    }
    return SpriteAddress(source,ivec2(uvec2(1u)<<uvec2(descriptor&255u,descriptor>>8u)),
        uvec2(wrap&3u,(wrap>>2u)&3u),region&65535u,region>>16u,uv);
}
ivec2 point_cell(SpriteAddress a) {
    return decoded_point_cell(setup,a.source,gl_FragCoord.xy,a.uv,a.size,a.mode,a.mn,a.mx,vec4(0));
}
ivec4 ct24_sprite_rgba() {
    ivec4 tint=ivec4(sprite_color+0.001);
    if((setups[setup]&2u)==0u) return tint;
    SpriteAddress a=address();
    vec4 texel;
#ifndef AT1_CT24_POINT
    if((setups[setup]&16384u)!=0u)
        texel=floor(clamp(decoded_linear(0u,a.uv,a.size,a.mode,a.mn,a.mx,false)+0.5,vec4(0),vec4(255)));
    else
#endif
        texel=decoded_tap(point_cell(a),0u,textureSize(decoded_tex,0));
    return clamp((ivec4(texel)*tint)>>7,ivec4(0),ivec4(255));
}
vec3 ct24_blend_rgb(ivec3 source_term,int destination_factor,vec3 destination) {
    ivec3 previous=ivec3(roundEven(destination*255.0));
    ivec3 rgb=(source_term+previous*destination_factor)>>7;
    return vec3(clamp(rgb,ivec3(0),ivec3(255)))/255.0;
}
vec4 ct24_over(ivec4 rgba,vec3 destination) {
    // Folding the integer destination addend into the numerator preserves
    // the signed floor while allowing ordered sprites to prepare source work
    // before acquiring the pixel interlock.
    return vec4(ct24_blend_rgb(rgba.rgb*rgba.a,128-rgba.a,destination),float(rgba.a)/255.0);
}
vec4 ct24_source(ivec4 rgba,uint mode) {
    if(mode==5u&&rgba.a==0) discard;
    if(mode==3u) return vec4(vec3(min((rgba.rgb*rgba.a)>>7,ivec3(255))),float(rgba.a))/255.0;
    return vec4(rgba)/255.0;
}
uint ct24_depth() { return min(setups[setup+32u],setups[setup+23u]); }
