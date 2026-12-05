#version 450
#extension GL_GOOGLE_include_directive : require
#include "material_fragment.glsl"
layout(location=0) out vec4 output_color;
void main() {
    vec4 texel = read_source();
    float coverage = any(notEqual(texel,vec4(0.0))) ? 1.0 : 0.0;
    float alpha = coverage*v_tint.a;
    if (!passes_alpha(v_alpha_test,alpha)) discard;
    // Resolve the straight RGB history mask before premultiplication.
    output_color = vec4(clamp(texel.rgb*v_tint.rgb,vec3(0.0),vec3(1.0))*alpha,alpha);
}
