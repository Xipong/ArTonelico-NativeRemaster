#version 450
layout(std430, set=0, binding=0) readonly buffer Snapshot {
    uint width; uint top; uint rows; uint count; uint samples[];
} source;
layout(location=0) out uint integer_depth;
void main() {
    uvec2 pixel = uvec2(gl_FragCoord.xy);
    uint index = (pixel.y - source.top) * source.width + pixel.x;
    integer_depth = source.samples[index];
    gl_FragDepth = clamp(uintBitsToFloat(source.samples[source.count + index]), 0.0, 1.0);
}
