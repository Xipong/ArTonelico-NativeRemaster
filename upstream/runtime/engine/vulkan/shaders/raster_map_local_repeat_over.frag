#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#define AT1_MAP_FEEDBACK
#include "raster_sampling.glsl"
#include "raster_fragment_input.glsl"
#include "raster_depth.glsl"

layout(input_attachment_index=0,set=2,binding=0) uniform subpassInput live_color;
layout(input_attachment_index=1,set=2,binding=1) uniform usubpassInput live_depth;
layout(location=0) out vec4 result_color;
layout(location=1) out uint result_depth;

void main() {
    RasterVertex frag=raster_fragment();
    uint previous=subpassLoad(live_depth).r;
    uint z=world_triangle_depth(frag,65535u);
    if (z<(previous&65535u)) discard;

    ivec4 rgba=repeat_modulate_source(frag);
    bool write_depth=uint(rgba.a)>=(setups[8]&255u);
    if (!write_depth && rgba.a==0) discard;
    vec4 old=subpassLoad(live_color);
    ivec3 dst=ivec3(roundEven(old.rgb*255.0));
    ivec3 rgb=clamp(dst+(((rgba.rgb-dst)*rgba.a)>>7),ivec3(0),ivec3(255));
    result_color=vec4(vec3(rgb)/255.0,old.a);
    result_depth=write_depth ? z : previous;
    gl_FragDepth=sample_depth(result_depth);
}
