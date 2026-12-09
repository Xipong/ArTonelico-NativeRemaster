#include "material_fragment.glsl"
#ifdef AT1_LOCAL_COLOR
layout(input_attachment_index=0,set=1,binding=0) uniform subpassInput backdrop_attachment;
vec4 read_backdrop() { return subpassLoad(backdrop_attachment); }
#else
layout(set=1,binding=0) uniform texture2D backdrop_image;
vec4 read_backdrop() { return texelFetch(backdrop_image,ivec2(gl_FragCoord.xy),0); }
#endif
layout(location=0) out vec4 output_color;

vec4 compose_coverage(float coverage) {
    uint alpha = uint(clamp(roundEven(coverage*v_tint.a*128.0),0.0,255.0));
    if (!passes_alpha(v_alpha_test,float(alpha)/255.0)) discard;
    vec4 previous = read_backdrop();
    vec3 destination = roundEven(previous.rgb*255.0);
    vec3 source = roundEven(clamp(v_tint.rgb,vec3(0.0),vec3(1.0))*255.0);
    // Keep the signed product until its final clamp; factors above one
    // are not representable by ordinary UNORM blend factors.
    vec3 rgb = clamp(floor((source-destination)*float(alpha)/128.0)+destination,
                     vec3(0.0),vec3(255.0));
    return vec4(rgb/255.0,previous.a);
}
