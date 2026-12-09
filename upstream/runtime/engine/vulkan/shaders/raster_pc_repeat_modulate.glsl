// The certified repeat material uses a normalized level-zero view. Solid
// texels are packed in the flat VS output for the same immutable binding.
ivec4 attachment_modulate_source(RasterVertex frag, vec4 material) {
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
    return source;
}
