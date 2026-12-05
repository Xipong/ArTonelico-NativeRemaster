#version 450
layout(set=0,binding=0) uniform sampler point_sampler;
layout(set=0,binding=2) uniform texture2D native_scene;
layout(location=0) out vec4 output_color;
layout(location=0) in vec2 first_uv;
layout(location=1) in vec2 pixel;
layout(location=2) flat in uint period_mask;
layout(location=3) flat in float unit;
// At exact 5:4 and 3:2, a four-point average has denominator 25
// or 9 in byte space; no half-byte ties.
void main() {
    vec2 weight = vec2((uvec2(pixel) & uvec2(period_mask)) + uvec2(1u)) * unit;
    vec3 a = textureLod(sampler2D(native_scene, point_sampler), first_uv, 0.0).rgb;
    vec3 b = textureLodOffset(sampler2D(native_scene, point_sampler), first_uv, 0.0, ivec2(1,0)).rgb;
    vec3 c = textureLodOffset(sampler2D(native_scene, point_sampler), first_uv, 0.0, ivec2(0,1)).rgb;
    vec3 d = textureLodOffset(sampler2D(native_scene, point_sampler), first_uv, 0.0, ivec2(1,1)).rgb;
    output_color = vec4(mix(mix(a,b,weight.x),mix(c,d,weight.x),weight.y),1.0);
}
