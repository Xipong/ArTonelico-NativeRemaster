#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#extension GL_ARB_fragment_shader_interlock : require
#include "raster_map_feedback.glsl"
layout(pixel_interlock_ordered) in;
// D32 is an exact, read-only snapshot at the start of this ordered run.
// The vertex supplies an upper bound; live integer Z still decides every
// accepted fragment under the interlock. Publish D32 once at the run boundary.
layout(early_fragment_tests) in;
layout(rgba8,set=2,binding=0) coherent uniform image2D map_live_color;
layout(r32ui,set=2,binding=1) coherent uniform uimage2D map_live_depth;
void main() {
    // Ordered map feedback accepts only three-vertex World primitives.
    RasterVertex frag=raster_fragment();
    precise vec3 dx=dFdxFine(frag.st), dy=dFdyFine(frag.st);
    uint b=setup_base(frag.si);
    ivec2 at=ivec2(frag.pos.xy);
    ivec4 rgba=shade_source(frag,b,dx,dy);
    MapFeedback blend=prepare_map_feedback(b,rgba);
    uint z=source_depth(frag);
#ifndef AT1_MAP_READ_ONLY_DEPTH
    bool accepts_depth=map_feedback_writes_depth(b,rgba);
#endif
    beginInvocationInterlockARB();
    uint previous_depth=imageLoad(map_live_depth,at).r;
    if(z>=previous_depth) {
        if(blend.writes_color)
            imageStore(map_live_color,at,apply_map_feedback(blend,imageLoad(map_live_color,at)));
#ifndef AT1_MAP_READ_ONLY_DEPTH
        // FB_ONLY commits RGB on both alpha outcomes.
        if(accepts_depth && z!=previous_depth) {
            imageStore(map_live_depth,at,uvec4(z,0u,0u,0u));
        }
#endif
    }
    endInvocationInterlockARB();
}
