#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#define AT1_STOCK_MODEL_TRIANGLES
#include "raster_sampling.glsl"
#include "raster_fragment_input.glsl"
#include "raster_pc_repeat_modulate.glsl"
layout(input_attachment_index=0,set=2,binding=0) uniform subpassInput live_color;
layout(input_attachment_index=1,set=2,binding=1) uniform usubpassInput live_depth;
layout(location=0) out vec4 result_color;
layout(location=1) out uint result_depth;
layout(depth_less) out float gl_FragDepth;

void main() {
    RasterVertex frag=raster_fragment();
    uint z=world_triangle_depth(frag,65535u);
    uint mode=raster.pabe_pass;
    ivec4 rgba;
    bool update_depth;
    if(mode==0u) {
        rgba=attachment_modulate_source(frag,frag.world_uv_bounds);
        update_depth=raster.alpha_only!=0u;
    } else {
        rgba=repeat_modulate_source(frag);
        update_depth=uint(rgba.a)>=(setups[setup_base(frag.si)+8u]&255u);
        if(!update_depth && rgba.a==0) discard;
    }
    // A passing read-only fragment preserves both depth planes. A source
    // behind the stored depth fails the D32 comparison before any write.
    result_depth=update_depth ? z : min(z,subpassLoad(live_depth).r);
    gl_FragDepth=float(result_depth)*(1.0/16777216.0);
    if(mode==2u) {
        ivec3 old=ivec3(roundEven(subpassLoad(live_color).rgb*255.0));
        ivec3 blended=clamp(old+(((rgba.rgb-old)*rgba.a)>>7),ivec3(0),ivec3(255));
        result_color=vec4(vec3(blended)/255.0,1.0);
    } else {
        precise float weight=float(rgba.a)/128.0;
        precise vec3 rgb=vec3(rgba.rgb)/255.0;
        rgb*=mix(1.0,weight,mode==1u || raster.pc_premultiply==1u);
        result_color=vec4(rgb,mode==0u && raster.pc_factor_alpha==2u ? 1.0 : weight);
    }
}
