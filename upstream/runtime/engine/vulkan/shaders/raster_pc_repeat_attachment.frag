#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#define AT1_STOCK_MODEL_TRIANGLES
#include "raster_sampling.glsl"
#include "raster_fragment_input.glsl"
#include "raster_pc_repeat_modulate.glsl"
layout(location=0) out vec4 result_color;
layout(location=1) out uint result_depth;
layout(depth_less) out float gl_FragDepth;

void main() {
    RasterVertex frag=raster_fragment();
    ivec4 source=attachment_modulate_source(frag,frag.world_uv_bounds);
    precise float weight=float(source.a)/128.0;
    precise vec3 rgb=vec3(source.rgb)/255.0;
    rgb*=mix(1.0,weight,raster.pc_premultiply==1u);
    result_color=vec4(rgb,weight);
    // In the paired domain every authoritative depth is also an exact D32
    // value. The comparison tests this source code even when both depth
    // outputs are masked off. No live R32 input is needed.
    result_depth=world_triangle_depth(frag,65535u);
    gl_FragDepth=float(result_depth)*(1.0/16777216.0);
}
