#version 450
#extension GL_GOOGLE_include_directive : require
#include "material_fragment.glsl"
layout(location=0) out vec4 output_color;
void main() {
    uvec4 c = straight_modulated();
    if (!passes_alpha(v_alpha_test,float(c.a)/255.0)) discard;
    uint weight = v_alpha_test >> 11u;
#ifdef AT1_SUBTRACTIVE_RGB
    output_color = vec4(vec3((c.rgb*weight)>>uvec3(8u))/255.0,0.0);
#else
    uvec3 rgb = (((c.rgb*weight)>>uvec3(8u))*c.a)>>uvec3(7u);
    output_color = vec4(vec3(rgb)/255.0,0.0);
#endif
}
