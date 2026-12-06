#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#extension GL_ARB_fragment_shader_interlock : require
#include "raster_sampling.glsl"
#include "raster_fragment_input.glsl"
#include "field_blend.glsl"
#include "raster_depth.glsl"
layout(pixel_interlock_ordered) in;
layout(rgba8,set=2,binding=9) coherent uniform image2D field_live_color;
layout(r32ui,set=2,binding=10) coherent uniform uimage2D field_live_depth;
void main() {
    RasterVertex frag=raster_fragment();
    ivec2 at=ivec2(frag.pos.xy);
    uint b=setup_base(frag.si),z=source_depth(frag);
    uvec4 c=uvec4(source_rgba(frag,b,vec3(0),vec3(0),true,false));
    uint alpha=c.a&255u;
    bool written=false;
    beginInvocationInterlockARB();
    if (z>=(imageLoad(field_live_depth,at).r&0xffffu)) {
        if (alpha!=0u) {
            vec4 previous=imageLoad(field_live_color,at);
            ivec3 rgb=field_blend(ivec3(roundEven(previous.rgb*255.0)),c.r|(c.g<<8u)|(c.b<<16u)|(alpha<<24u));
            imageStore(field_live_color,at,vec4(vec3(rgb)/255.0,previous.a));
        }
        if (alpha>=(setups[b+8u]&255u)) {
            imageStore(field_live_depth,at,uvec4(z,0u,0u,0u));
            written=true;
        }
    }
    endInvocationInterlockARB();
    if (!written)discard;
    gl_FragDepth=sample_depth(z);
}
