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
    uint b=setup_base(frag.si);
    ivec2 at=ivec2(frag.pos.xy);
#ifdef AT1_MAP_REPEAT_OVER
    // The immutable repeat-over route already proves MODULATE/TCC, CT24,
    // unmasked RGB and source-over. Reuse its exact level-zero taps and
    // uniform-texel/alpha-only sampling without decoding general setup modes.
    ivec4 rgba=repeat_modulate_source(frag);
    MapFeedback blend=MapFeedback(rgba.rgb*rgba.a,128-rgba.a,0u,
        uvec4(0u,0u,0u,255u),rgba.a!=0);
#else
    precise vec3 dx=dFdxFine(frag.st), dy=dFdyFine(frag.st);
    ivec4 rgba=shade_source(frag,b,dx,dy);
    MapFeedback blend=prepare_map_feedback(b,rgba);
#endif
    uint z=source_depth(frag);
    bool has_effect=blend.writes_color;
#ifndef AT1_MAP_READ_ONLY_DEPTH
    bool accepts_depth=map_feedback_writes_depth(b,rgba);
    has_effect=has_effect || accepts_depth;
#endif
    beginInvocationInterlockARB();
    // Every invocation still executes its single ordered begin/end pair.
    // Fully neutral fragments need neither a live Z read nor a comparison.
    if(has_effect) {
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
    }
    endInvocationInterlockARB();
}
