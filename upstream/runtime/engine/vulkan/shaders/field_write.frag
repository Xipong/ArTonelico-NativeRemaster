#version 450
#extension GL_GOOGLE_include_directive : require
#include "raster_depth.glsl"
layout(std430,set=1,binding=0) readonly buffer FieldMeta { uvec4 field_meta[]; };
layout(std430,set=0,binding=11) readonly buffer FieldResults { uint field_results[]; };
layout(location=0) out uint integer_depth;
void main() {
    uvec4 bounds=field_meta[1];
    uvec2 p=uvec2(gl_FragCoord.xy)-bounds.xy;
    if(any(greaterThanEqual(p,bounds.zw))) discard;
    uint packed_value=field_results[p.y*bounds.z+p.x];
    if(packed_value==0u) discard;
    integer_depth=packed_value&0xffffu;
    gl_FragDepth=sample_depth(integer_depth);
}
