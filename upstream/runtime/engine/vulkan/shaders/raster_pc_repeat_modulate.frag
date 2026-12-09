#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#define AT1_STOCK_MODEL_TRIANGLES
#include "raster_sampling.glsl"
#include "raster_fragment_input.glsl"
#include "raster_pc_repeat_modulate.glsl"
layout(depth_less) out float gl_FragDepth;
#ifdef AT1_REPEAT_ATTACHMENT
layout(location=0) out vec4 result_color;
layout(location=1) out uint result_depth;
#else
layout(location=0,index=0) out vec4 result_color;
layout(location=0,index=1) out vec4 result_weight;
#endif

void main() {
    RasterVertex frag=raster_fragment();
#ifdef AT1_REPEAT_ATTACHMENT
    ivec4 source=attachment_modulate_source(frag,frag.world_uv_bounds);
#else
    // The indirect instance supplies flat repeat bounds and its depth limit.
    vec4 material=frag.world_uv_bounds;
    ivec4 source=attachment_modulate_source(frag,material);
#endif
    precise float weight=float(source.a)/128.0;
    precise vec3 rgb=vec3(source.rgb)/255.0;
    rgb*=mix(1.0,weight,raster.pc_premultiply==1u);
#ifdef AT1_REPEAT_ATTACHMENT
    // The D32 compare sees the same integer depth as the paired attachment.
    result_color=vec4(rgb,weight);
    result_depth=world_triangle_depth(frag,65535u);
    gl_FragDepth=float(result_depth)*(1.0/16777216.0);
#else
    float alpha=mix(float(uint(source.a)&255u)/255.0,weight,raster.pc_factor_alpha!=0u);
    result_color=vec4(rgb,alpha);
    result_weight=vec4(weight);
    // Both limits and the origin are 24-bit GS integers. Their in-range
    // sum with the integral delta is exact in binary32. Larger sums round
    // above the limit and smaller sums clamp to zero in either domain.
    float origin=float(frag.world_depth_origin_plus_one-1u);
    gl_FragDepth=clamp(origin+floor(frag.depth_delta),0.0,material.z)*(1.0/16777216.0);
#endif
}
