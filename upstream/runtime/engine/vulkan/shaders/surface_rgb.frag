#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0, binding=1) uniform texture2D source;
layout(std140, set=0, binding=2) uniform RgbChart { uvec4 chart; uint surround_color; };
layout(location=0) out vec4 color;
void main() {
    ivec2 size = textureSize(source, 0);
    vec2 normalized = gl_FragCoord.xy / vec2(chart.xy);
    float scale = uintBitsToFloat(chart.z);
    vec2 canonical = vec2((normalized.x - 0.5 * (1.0 - scale)) / scale, normalized.y);
    bool outside_x = canonical.x < 0.0 || canonical.x >= 1.0;
    uint fade = chart.w;
    if (canonical.y < 0.0 || canonical.y >= 1.0 || (outside_x && fade == 0u)) discard;
    float source_x = floor(canonical.x * float(size.x));
    int column = int(clamp(source_x, 0.0, float(size.x - 1)));
    int row = min(int(canonical.y * float(size.y)), size.y - 1);
    uvec3 rgb = uvec3(round(texelFetch(source, ivec2(column, row), 0).rgb * 255.0));
    if (outside_x) {
        uvec3 surround = uvec3(surround_color, surround_color >> 8u, surround_color >> 16u) & uvec3(255u);
        float distance = max(-source_x - 1.0, source_x - float(size.x));
        uint weight = uint(min(distance, float(fade)));
        rgb = (rgb * (fade - weight) + surround * weight) / fade;
    }
    color = vec4(vec3(rgb) / 255.0, 0.0);
}
