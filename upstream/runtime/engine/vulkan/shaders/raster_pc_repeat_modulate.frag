#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#define AT1_STOCK_MODEL_TRIANGLES
#include "raster_sampling.glsl"
#include "raster_fragment_input.glsl"
#include "raster_depth.glsl"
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
    if (material.x>0.0) {
        float q=frag.st.z==0.0 ? 1.0 : frag.st.z;
        precise vec2 position=clamp(frag.st.xy/q,-material.xy,material.xy);
        ivec4 sample_rgba=ivec4(pc_round_sample(textureLod(sampler2D(decoded_tex,decoded_sampler),position,0.0)*255.0));
        source=clamp((sample_rgba*source)>>7,ivec4(0),ivec4(255));
    }
    precise float weight=float(source.a)/128.0;
    precise vec3 rgb=vec3(source.rgb)/255.0;
    if (raster.pc_premultiply==1u) rgb*=weight;
    float alpha=raster.pc_factor_alpha!=0u ? weight : float(uint(source.a)&255u)/255.0;
    result_color=vec4(rgb,alpha);
    result_weight=vec4(weight);
    gl_FragDepth=sample_depth(world_triangle_depth(frag,uint(material.z)));
}
