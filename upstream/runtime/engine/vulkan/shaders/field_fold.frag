#version 450
#extension GL_GOOGLE_include_directive : require
#include "field_resolve.glsl"
#include "raster_depth.glsl"
#include "raster_parameters.glsl"
layout(r32ui,set=0,binding=10) uniform uimage2D field_live_depth;
void main() {
    uvec2 at=uvec2(gl_FragCoord.xy);
    // GEQUAL writes can only raise Z16. An immediate gather has already
    // removed every candidate below the incoming raster threshold.
    uint initial=raster.hardware_z!=0u ? 0u : imageLoad(field_live_depth,ivec2(at)).r;
    uint packed_value=fold_field(at,initial);
    if(packed_value==0u) discard;
    uint z=packed_value&0xffffu;
    imageStore(field_live_depth,ivec2(at),uvec4(z,0u,0u,0u));
    gl_FragDepth=sample_depth(z);
}
