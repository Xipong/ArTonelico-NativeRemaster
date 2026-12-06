vec4 pc_scene_canvas_over(uvec4 dst, uvec4 src, uint preserve_alpha) {
    uvec4 result = dst;
    if (src.a != 0u) {
        ivec3 rgb = ivec3(dst.rgb) + (((ivec3(src.rgb) - ivec3(dst.rgb)) * int(src.a)) >> uvec3(7u));
        result = uvec4(uvec3(rgb), (preserve_alpha != 0u ? dst.a : src.a));
    }
    return vec4(result) / 255.0;
}

