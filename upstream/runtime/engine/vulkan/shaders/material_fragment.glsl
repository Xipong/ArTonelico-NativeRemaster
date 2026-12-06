layout(set=0,binding=0) uniform texture2D source_image;
layout(set=0,binding=1) uniform sampler scene_sampler;
layout(location=0) in vec2 v_uv;
layout(location=1) in vec4 v_tint;
layout(location=2) flat in uint v_alpha_test;

bool passes_alpha(uint test, float alpha) {
    uint comparison = (test >> 8u) & 7u;
    if (comparison == 0u) return true;
    uint reference = test & 255u;
    uint value = uint(floor(clamp(alpha,0.0,1.0)*255.0+0.5));
    switch(comparison) {
        case 2u: return value < reference;
        case 3u: return value <= reference;
        case 4u: return value == reference;
        case 5u: return value >= reference;
        case 6u: return value > reference;
        case 7u: return value != reference;
        default: return false;
    }
}
vec4 read_source() {
    return texture(sampler2D(source_image,scene_sampler),v_uv);
}
vec4 source_color() {
    vec4 texel = read_source();
    float alpha = texel.a * v_tint.a;
    if (!passes_alpha(v_alpha_test,alpha)) discard;
    return vec4(texel.rgb*v_tint.rgb*v_tint.a,alpha);
}
uvec4 straight_modulated() {
    // Filter straight color and opacity separately. Target alpha is masked out.
    uvec4 sample_bytes = uvec4(roundEven(read_source()*255.0));
    uvec4 tint_bytes = uvec4(clamp(roundEven(v_tint*128.0),vec4(0.0),vec4(255.0)));
    return min((sample_bytes*tint_bytes)>>uvec4(7u),uvec4(255u));
}
