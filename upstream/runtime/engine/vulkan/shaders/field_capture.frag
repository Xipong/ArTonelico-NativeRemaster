#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#include "raster_sampling.glsl"
#include "raster_fragment_input.glsl"
layout(std430,set=1,binding=0) readonly buffer FieldMeta { uvec4 field_meta[]; };
layout(std430,set=1,binding=1) buffer FieldSamples { uint field_samples[]; };
uint field_address(uint shape,uvec2 at) {
    uvec4 r=field_meta[2u+2u*shape];
    uvec2 p=at-r.xy;
    if(any(greaterThanEqual(p,r.zw))) return 0xffffffffu;
    return field_meta[3u+2u*shape].x+p.y*r.z+p.x;
}
void main() {
    RasterVertex frag=raster_fragment();
    uint at=field_address(frag.field_index,uvec2(frag.pos.xy));
    if (at==0xffffffffu) return;
    uint b=setup_base(frag.si);
    uvec4 c=uvec4(source_rgba(frag,b,vec3(0),vec3(0),true,false));
    uint alpha=c.a&255u;
    bool writes_depth=alpha>=(setups[b+8u]&255u);
    if (alpha!=0u || writes_depth) {
        field_samples[at]=source_depth(frag)|(alpha!=0u?65536u:0u)|(writes_depth?131072u:0u);
        if(alpha!=0u)
            field_samples[uint(field_samples.length())/2u+at]=c.r|(c.g<<8u)|(c.b<<16u)|(alpha<<24u);
    }
}
