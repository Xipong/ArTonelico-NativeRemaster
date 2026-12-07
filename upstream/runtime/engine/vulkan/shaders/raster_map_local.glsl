#include "raster_shading.glsl"
#include "raster_map_feedback.glsl"

layout(input_attachment_index=0,set=2,binding=0) uniform subpassInput map_live_color;
layout(input_attachment_index=1,set=2,binding=1) uniform usubpassInput map_live_depth;
layout(location=0) out vec4 result_color;
layout(location=1) out uint result_depth;

void main() {
    RasterVertex frag=discrete_fragment(raster_fragment());
    precise vec3 dx=dFdxFine(frag.st), dy=dFdyFine(frag.st);
    uint b=setup_base(frag.si);
    uint previous=subpassLoad(map_live_depth).r;
    uint z=source_depth(frag);
    if (z<(previous&65535u)) discard;
    ivec4 rgba=shade_source(frag,b,dx,dy);
    // CT24 has no alpha byte to write. A zero source-alpha weight leaves
    // destination RGB unchanged when the blend's last operand is Cd.
    if (rgba.a==0 && (setups[b+3u]&15u)==1u && ((setups[b+7u]>>16u)&15u)==4u) discard;
    result_color=map_feedback_color(frag,b,rgba,subpassLoad(map_live_color));
    // The owner proves that D32 is an exact view of the current raw sample.
    // Re-emitting it preserves Z when FB_ONLY writes color on alpha failure.
    result_depth=map_feedback_writes_depth(b,rgba)?z:previous;
    gl_FragDepth=sample_depth(result_depth);
}
