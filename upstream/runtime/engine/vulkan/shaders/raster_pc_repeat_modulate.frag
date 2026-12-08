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
    uint b=setup_base(frag.si);
    precise float bias=(frag.si&TRUNCATE_TEST_ALPHA)!=0u ? 0.0 : 0.001;
    ivec4 source=ivec4(frag.col+vec4(0.001,0.001,0.001,bias));
    if ((setups[b]&F_TME)!=0u) {
        uint exponent=setups[b+15u];
        precise vec2 size=vec2(1u<<(exponent&255u),1u<<(exponent>>8u));
        float q=frag.st.z==0.0 ? 1.0 : frag.st.z;
        // Match the GS texel-space rounding and clamp even for large ST/Q.
        precise vec2 texel=(frag.st.xy/q)*size;
        precise vec2 position=clamp(texel,vec2(-1e30),vec2(1e30))/size;
        ivec4 sample_rgba=ivec4(pc_round_sample(textureLod(sampler2D(decoded_tex,decoded_sampler),position,0.0)*255.0));
        source=clamp((sample_rgba*source)>>7,ivec4(0),ivec4(255));
    }
    precise float weight=float(source.a)/128.0;
    precise vec3 rgb=vec3(source.rgb)/255.0;
    if (raster.pc_premultiply==1u) rgb*=weight;
    float alpha=raster.pc_factor_alpha!=0u ? weight : float(uint(source.a)&255u)/255.0;
    result_color=vec4(rgb,alpha);
    result_weight=vec4(weight);
    gl_FragDepth=sample_depth(world_triangle_depth(frag,setups[b+23u]));
}
