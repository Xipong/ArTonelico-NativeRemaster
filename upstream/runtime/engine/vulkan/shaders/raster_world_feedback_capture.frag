#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#define AT1_MAP_FEEDBACK
#include "raster_sampling.glsl"
#include "raster_fragment_input.glsl"
#define AT1_FIELD_META_SET 2
#include "field_address.glsl"
layout(std430,set=2,binding=1) writeonly buffer FieldSamples { uint field_samples[]; };

void main() {
    RasterVertex frag=raster_fragment();
    precise vec3 dx=dFdxFine(frag.st), dy=dFdyFine(frag.st);
    uint shape=frag.field_index-field_meta[0].y;
    if(shape>=field_meta[0].x || gl_HelperInvocation) return;
    uint at=field_address(shape,uvec2(frag.pos.xy));
    if(at==0xffffffffu) return;
    uint b=setup_base(frag.si);
    uvec4 c=uvec4(shade_source(frag,b,dx,dy));
    uint alpha=c.a&255u;
    bool writes_depth=alpha>=(setups[b+8u]&255u);
    bool writes_color=alpha!=0u || field_meta[0].z!=0u;
    if(writes_color || writes_depth) {
        field_samples[at]=(field_meta[0].w<<field_sample_epoch_shift)|source_depth(frag)|
            (writes_color?65536u:0u)|(writes_depth?131072u:0u);
        if(writes_color)
            field_samples[uint(field_samples.length())/2u+at]=c.r|(c.g<<8u)|(c.b<<16u)|(alpha<<24u);
    }
}
