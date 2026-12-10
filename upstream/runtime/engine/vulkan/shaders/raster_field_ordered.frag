#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#extension GL_ARB_fragment_shader_interlock : require
#define AT1_FIELD_INTERLOCK
#include "raster_sampling.glsl"
#include "raster_fragment_input.glsl"
layout(pixel_interlock_ordered) in;
layout(early_fragment_tests) in;
layout(rgba8,set=2,binding=9) coherent uniform image2D field_live_color;
layout(r32ui,set=2,binding=10) coherent uniform uimage2D field_live_depth;
layout(set=2,binding=11) uniform texture2D field_raster_depth;
void main() {
    RasterVertex frag=raster_fragment();
    ivec2 at=ivec2(frag.pos.xy);
    uint b=setup_base(frag.si),z=source_depth(frag);
    uvec4 c=uvec4(0u);
    // Flat layers already use a tight early depth bound. Sample the stable
    // plane only when the coarse bound leaves meaningful rejection work.
    float source_z=float(z)*(1.0/16777216.0);
    bool coarse_bound=frag.pos.z>source_z+(64.0/16777216.0);
    bool visible=!coarse_bound || source_z>=texelFetch(field_raster_depth,at,0).r;
    if(visible)c=uvec4(source_rgba(frag,b,vec3(0),vec3(0),true,false));
    uint alpha=c.a&255u;
    bool accepts_depth=visible && alpha>=(setups[b+8u]&255u);
    uint packed_color=c.r|(c.g<<8u)|(c.b<<16u)|(alpha<<24u);
    ivec3 source=ivec3(uvec3(packed_color,packed_color>>8u,packed_color>>16u)&uvec3(255u));
    int factor=int(packed_color>>24u);
    ivec3 source_term=source*factor;
    int destination_factor=128-factor;
    beginInvocationInterlockARB();
    if (alpha!=0u || accepts_depth) {
        uint previous_depth=imageLoad(field_live_depth,at).r;
        if (z>=previous_depth) {
            if (alpha!=0u) {
                vec4 previous=imageLoad(field_live_color,at);
                ivec3 rgb=clamp((source_term+ivec3(roundEven(previous.rgb*255.0))*destination_factor)>>7,ivec3(0),ivec3(255));
                imageStore(field_live_color,at,vec4(vec3(rgb)/255.0,previous.a));
            }
            if (accepts_depth && z!=previous_depth) {
                imageStore(field_live_depth,at,uvec4(z,0u,0u,0u));
            }
        }
    }
    endInvocationInterlockARB();
}
