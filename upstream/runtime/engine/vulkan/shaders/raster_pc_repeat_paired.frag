#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#define AT1_STOCK_MODEL_TRIANGLES
#include "raster_sampling.glsl"
#include "raster_fragment_input.glsl"
layout(input_attachment_index=0,set=2,binding=0) uniform subpassInput live_color;
layout(input_attachment_index=1,set=2,binding=1) uniform usubpassInput live_depth;
layout(location=0) out vec4 result_color;
layout(location=1) out uint result_depth;
layout(depth_less) out float gl_FragDepth;

void main() {
    RasterVertex frag=raster_fragment();
    uint z=world_triangle_depth(frag,65535u);
    uint previous=subpassLoad(live_depth).r;
    // Paired admission keeps R32 and D32 at the same exact Z16. A source
    // behind it fails either alpha outcome, before texture or blend work.
    if(z<previous) discard;
    ivec4 rgba=repeat_modulate_source(frag);
    bool update_depth=uint(rgba.a)>=(setups[setup_base(frag.si)+8u]&255u);
    if(!update_depth && rgba.a==0) discard;
    // A passing read-only fragment preserves both depth planes.
    result_depth=update_depth ? z : min(z,previous);
    gl_FragDepth=float(result_depth)*(1.0/16777216.0);
    if(raster.paired_blend==2u) {
        ivec3 old=ivec3(roundEven(subpassLoad(live_color).rgb*255.0));
        ivec3 blended=clamp(old+(((rgba.rgb-old)*rgba.a)>>7),ivec3(0),ivec3(255));
        result_color=vec4(vec3(blended)/255.0,1.0);
    } else {
        precise float weight=float(rgba.a)/128.0;
        precise vec3 rgb=vec3(rgba.rgb)/255.0;
        rgb*=weight;
        result_color=vec4(rgb,weight);
    }
}
