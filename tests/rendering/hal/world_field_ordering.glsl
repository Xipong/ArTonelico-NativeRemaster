const uint width = 512u;
const uint height = 256u;
const uint pixel_count = width * height;
layout(push_constant) uniform Workload { uint layers; uint compact; } workload;

uvec4 bounds(uint layer) {
    if (workload.compact == 0u) return uvec4(0u, 0u, width, height);
    return uvec4((layer * 37u) % 320u, (layer * 23u) % 128u, 192u, 128u);
}

uint pixel_index(uvec2 at) {
    return at.y * width + at.x;
}

uint sample_index(uvec2 at, uint layer, uvec4 rect) {
    uvec2 local = at - rect.xy;
    return layer * rect.z * rect.w + local.y * rect.z + local.x;
}

uvec2 source_sample(uvec2 at, uint layer) {
    // Includes alpha 0/AREF 0, AFAIL FB_ONLY, Z rejections, GEQUAL ties,
    // factors above 128, and positive and negative signed blend products.
    uint alpha = (at.x + 3u * at.y + 39u * layer) & 255u;
    uint ref = ((layer % 5u) == 1u) ? 128u : 0u;
    uint z = 2048u + ((layer % 6u) << 10u) + ((at.x + at.y) & 63u);
    uvec3 rgb = (at.xyx * uvec3(3u, 7u, 11u) + layer * uvec3(29u, 13u, 47u)) & 255u;
    return uvec2(rgb.x | (rgb.y << 8u) | (rgb.z << 16u) | (alpha << 24u),
                 z | (ref << 16u) | 0x80000000u);
}

uvec2 compose(uvec2 pixel, uvec2 src) {
    uint z = src.y & 65535u;
    if (z < pixel.y) return pixel;
    uint alpha = src.x >> 24u;
    uint ref = (src.y >> 16u) & 255u;
    if (alpha != 0u) {
        ivec3 cs = ivec3(uvec3(src.x, src.x >> 8u, src.x >> 16u) & 255u);
        ivec3 dst = ivec3(uvec3(pixel.x, pixel.x >> 8u, pixel.x >> 16u) & 255u);
        uvec3 rgb = uvec3(clamp(dst + (((cs - dst) * int(alpha)) >> 7), 0, 255));
        pixel.x = rgb.x | (rgb.y << 8u) | (rgb.z << 16u) | (pixel.x & 0xff000000u);
    }
    if (alpha >= ref) pixel.y = z;
    return pixel;
}

#ifndef FIELD_VERTEX
layout(set = 0, binding = 0, std430) coherent buffer Pixels {
    uint color[pixel_count];
    uint depth[pixel_count];
};
#ifndef FIELD_ORDERED
layout(set = 0, binding = 1, std430) buffer Samples { uvec2 samples[]; };
#endif
#endif