#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#extension GL_ARB_fragment_shader_interlock : require
#include "raster_shading.glsl"
#include "raster_map_feedback.glsl"
layout(pixel_interlock_ordered) in;
layout(rgba8,set=2,binding=0) coherent uniform image2D map_live_color;
layout(r32ui,set=2,binding=1) coherent uniform uimage2D map_live_depth;
void main() {
    // Ordered map feedback accepts only three-vertex World primitives.
    RasterVertex frag=raster_fragment();
    precise vec3 dx=dFdxFine(frag.st), dy=dFdyFine(frag.st);
    uint b=setup_base(frag.si);
    ivec2 at=ivec2(frag.pos.xy);
    ivec4 rgba=shade_source(frag,b,dx,dy);
    uint z=source_depth(frag);
    bool write_depth=false;
    beginInvocationInterlockARB();
    if(z>=(imageLoad(map_live_depth,at).r&65535u)) {
        imageStore(map_live_color,at,map_feedback_color(frag,b,rgba,imageLoad(map_live_color,at)));
        // FB_ONLY commits RGB on both alpha outcomes.
        if(map_feedback_writes_depth(b,rgba)) {
            imageStore(map_live_depth,at,uvec4(z,0u,0u,0u));
            write_depth=true;
        }
    }
    endInvocationInterlockARB();
    if(!write_depth) discard;
    gl_FragDepth=sample_depth(z);
}
