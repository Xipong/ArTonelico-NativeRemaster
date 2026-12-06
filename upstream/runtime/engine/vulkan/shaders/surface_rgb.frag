#version 450
layout(std430, set=0, binding=0) readonly buffer Image {
    uvec4 size; uvec4 chart; uint samples[];
} source;
layout(location=0) out vec4 color;
void main() {
    vec2 normalized = gl_FragCoord.xy / vec2(source.size.zw);
    float scale = uintBitsToFloat(source.chart.x);
    vec2 canonical = vec2((normalized.x - 0.5 * (1.0 - scale)) / scale, normalized.y);
    bool outside_x = canonical.x < 0.0 || canonical.x >= 1.0;
    uint fade = source.chart.y;
    if (canonical.y < 0.0 || canonical.y >= 1.0 || (outside_x && fade == 0u)) discard;
    float source_x = floor(canonical.x * float(source.size.x));
    uint column = uint(clamp(source_x, 0.0, float(source.size.x - 1u)));
    uint row = min(uint(canonical.y * float(source.size.y)), source.size.y - 1u);
    uint value = source.samples[row * source.size.x + column];
    uvec3 rgb = uvec3(value, value >> 8u, value >> 16u) & uvec3(255u);
    if (outside_x) {
        uint surround_color = source.chart.z;
        uvec3 surround = uvec3(surround_color, surround_color >> 8u, surround_color >> 16u) & uvec3(255u);
        float distance = max(-source_x - 1.0, source_x - float(source.size.x));
        uint weight = uint(min(distance, float(fade)));
        rgb = (rgb * (fade - weight) + surround * weight) / fade;
    }
    color = vec4(vec3(rgb) / 255.0, 0.0);
}
