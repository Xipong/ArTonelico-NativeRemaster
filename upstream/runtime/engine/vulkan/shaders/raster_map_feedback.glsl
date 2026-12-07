vec4 map_feedback_color(RasterVertex frag, uint b, ivec4 rgba, vec4 previous_color) {
    uvec4 previous=uvec4(roundEven(clamp(previous_color,vec4(0),vec4(1))*255.0));
    vec4 value=color(frag,native_shaded(frag,b,rgba,previous,false,false));
    bool ct24=(setups[b+3u]&15u)==1u;
    return vec4(value.rgb,ct24?float(previous.a)/255.0:value.a);
}

bool map_feedback_writes_depth(uint b, ivec4 rgba) {
    return uint(rgba.a)>=(setups[b+8u]&255u);
}
