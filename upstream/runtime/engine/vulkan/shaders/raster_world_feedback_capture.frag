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
#ifdef AT1_STOCK_LEVEL_ZERO
    // The material owner proved that neither mip selection nor the native
    // anisotropic footprint is observed. Keep exact point/bilinear taps and
    // alpha coverage, without derivative work or the general sampler path.
    const vec3 dx=vec3(0.0), dy=vec3(0.0);
#else
    precise vec3 dx=dFdxFine(frag.st), dy=dFdyFine(frag.st);
#endif
    uint shape=frag.field_index-field_meta[0].y;
    if(shape>=field_meta[0].x || gl_HelperInvocation) return;
    uvec2 pixel=uvec2(frag.pos.xy);
    uint at=field_address(shape,pixel);
    if(at==0xffffffffu) return;
    uint z=source_depth(frag);
    uint b=setup_base(frag.si);
    // GEQUAL writes can only raise Z16 within this fold. Equal Z and
    // FB_ONLY at a passing Z must still reach the ordered consumer.
    // Avoid adding a per-pixel fetch to the inexpensive untextured path.
    if((setups[b]&F_TME)!=0u && z<(texelFetch(dst_depth,ivec2(pixel),0).r&0xffffu)) return;
    uvec4 c=uvec4(shade_source(frag,b,dx,dy));
    uint alpha=c.a&255u;
    bool writes_depth=alpha>=(setups[b+8u]&255u);
    bool writes_color=alpha!=0u || field_meta[0].z!=0u;
    if(writes_color || writes_depth) {
        field_samples[at]=(field_meta[0].w<<field_sample_epoch_shift)|z|
            (writes_color?65536u:0u)|(writes_depth?131072u:0u);
        if(writes_color)
            field_samples[uint(field_samples.length())/2u+at]=c.r|(c.g<<8u)|(c.b<<16u)|(alpha<<24u);
    }
}
