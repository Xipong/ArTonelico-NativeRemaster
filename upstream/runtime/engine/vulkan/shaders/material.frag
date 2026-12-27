#version 450
#extension GL_GOOGLE_include_directive : require
#include "material_fragment.glsl"
layout(location=0) out vec4 output_color;
#ifndef AT1_CAMERA_MATERIAL
void main() { output_color = source_color(); }
#else
void main() {
    vec4 texel=read_source();
    // Opaque camera materials keep independent coverage in the alpha
    // channel. Constant dissolves do not sample the camera's coverage.
    bool straight=(v_alpha_test & (1u<<20u))!=0u;
    bool constant_mix=(v_alpha_test & (1u<<21u))!=0u;
    float a=constant_mix ? v_tint.a : texel.a*v_tint.a;
    if (!passes_alpha(v_alpha_test,a)) discard;
    output_color=vec4(texel.rgb*v_tint.rgb*(straight ? 1.0 : v_tint.a),a);
}

#endif
