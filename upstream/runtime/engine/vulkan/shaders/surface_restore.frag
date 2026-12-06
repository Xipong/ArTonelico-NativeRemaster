#version 450
layout(std430, set=0, binding=0) readonly buffer Snapshot {
    uint width; uint top; uint rows; uint count; uint samples[];
} source;
layout(location=0) out vec4 color;
layout(location=1) out uint integer_depth;
void main() {
    uvec2 pixel = uvec2(gl_FragCoord.xy);
    uint index = (pixel.y - source.top) * source.width + pixel.x;
    uint rgba = source.samples[index];
    color = vec4(uvec4(rgba, rgba >> 8u, rgba >> 16u, rgba >> 24u) & uvec4(255u)) / 255.0;
    integer_depth = source.samples[source.count + index];
    gl_FragDepth = clamp(uintBitsToFloat(source.samples[source.count * 2u + index]), 0.0, 1.0);
}
