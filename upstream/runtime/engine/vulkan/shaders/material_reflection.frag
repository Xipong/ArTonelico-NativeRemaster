#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#include "material_coverage.glsl"

// The body mask stores unity at 128 (expanded to UNORM 255). DATE=1,
// DATM=0 excludes pixels already marked by the mask or a previous coat.
void main() {
    vec4 texel = read_source();
    vec4 previous = read_backdrop();
    float a = texel.a*v_tint.a;
    if (previous.a == 1.0 || !passes_alpha(v_alpha_test,a)) discard;
    vec3 reflection = clamp(texel.rgb*v_tint.rgb,vec3(0.0),vec3(1.0));
    output_color = vec4(previous.rgb + previous.a*reflection,a);
}
