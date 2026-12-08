#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#define AT1_STOCK_MODEL_TRIANGLES
#include "raster_sampling.glsl"
#include "raster_fragment_input.glsl"
layout(depth_less) out float gl_FragDepth;
layout(location=0,index=0) out vec4 result_color;
layout(location=0,index=1) out vec4 result_weight;

void main() {
    RasterVertex frag=raster_fragment();
    // This pipeline receives flat, normalized repeat bounds and depth limit
    // for the exact indirect instance that produced the triangle.
    vec4 material=frag.world_uv_bounds;
    precise float bias=material.w;
    ivec4 source=ivec4(frag.col+vec4(0.001,0.001,0.001,bias));
    if (material.x!=0.0) {
        ivec4 sample_rgba;
        if (material.x<0.0) {
            // The immutable level is a single RGBA8 color. The two halves
            // travel in exact numeric floats, including every alpha pattern.
            uvec2 halves=uvec2(-material.x-1.0,material.y);
            sample_rgba=ivec4(halves.x&255u,halves.x>>8u,halves.y&255u,halves.y>>8u);
        } else {
            float q=mix(frag.st.z,1.0,frag.st.z==0.0);
            precise vec2 position=clamp(frag.st.xy/q,-material.xy,material.xy);
            // The decoded view is RGBA8_UNORM. Every filtered channel is in [0,1],
            // so truncating after the half-byte bias already produces [0,255].
            vec4 sampled=textureLod(sampler2D(decoded_tex,decoded_sampler),position,0.0);
            sample_rgba=ivec4(sampled*255.0+0.5);
        }
        source=clamp((sample_rgba*source)>>7,ivec4(0),ivec4(255));
    }
    precise float weight=float(source.a)/128.0;
    precise vec3 rgb=vec3(source.rgb)/255.0;
    rgb*=mix(1.0,weight,raster.pc_premultiply==1u);
    float alpha=mix(float(uint(source.a)&255u)/255.0,weight,raster.pc_factor_alpha!=0u);
    result_color=vec4(rgb,raster.pc_factor_alpha==2u ? 1.0 : alpha);
    result_weight=vec4(weight);
    // Both limits and the origin are 24-bit GS integers. Their in-range
    // sum with the integral delta is exact in binary32. Larger sums round
    // above the limit and smaller sums clamp to zero in either domain.
    float origin=float(frag.world_depth_origin_plus_one-1u);
    gl_FragDepth=clamp(origin+floor(frag.depth_delta),0.0,material.z)*(1.0/16777216.0);
}
