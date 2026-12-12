#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#extension GL_ARB_fragment_shader_interlock : require
#define AT1_STOCK_MODEL_TRIANGLES
#define AT1_STOCK_LEVEL_ZERO true
#include "raster_shading.glsl"

// Both alpha outcomes use the same hardware RGB blend. Only the depth
// update depends on the gate. D32 stays a lower bound during the run.
layout(pixel_interlock_ordered) in;
layout(early_fragment_tests) in;
layout(r32ui,set=2,binding=1) coherent uniform uimage2D live_depth;
layout(location=0) out vec4 result_color;

void main() {
    RasterVertex frag=raster_fragment();
    uint b=setup_base(frag.si);
    uint z=world_triangle_depth(frag,65535u);
    ivec4 rgba=shade_source(frag,b,dFdxFine(frag.st),dFdyFine(frag.st));
    bool update=alpha_passes(uint(rgba.a),b);
    result_color=pc_material_color(pc_source_blend(rgba,b));
    ivec2 at=ivec2(frag.pos.xy);
    // Transparent rejected texels leave both attachments unchanged.
    bool visible=update || rgba.a!=0;
    beginInvocationInterlockARB();
    if(visible) {
        uint previous=imageLoad(live_depth,at).r;
        visible=z>=previous;
        if(update && z>previous) imageStore(live_depth,at,uvec4(z,0u,0u,0u));
    }
    endInvocationInterlockARB();
    if(!visible) discard;
}
