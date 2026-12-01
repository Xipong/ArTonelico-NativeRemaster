#version 450
#extension GL_GOOGLE_include_directive : require
#ifdef FIELD_ORDERED
#extension GL_ARB_fragment_shader_interlock : require
layout(pixel_interlock_ordered) in;
#endif
#include "world_field_ordering.glsl"

layout(location = 0) flat in uint layer;
void main() {
    uvec2 at = uvec2(gl_FragCoord.xy);
    uvec2 src = source_sample(at, layer);
#ifdef FIELD_ORDERED
    uint index = pixel_index(at);
    beginInvocationInterlockARB();
    uvec2 previous = uvec2(color[index], depth[index]);
    uvec2 next = compose(previous, src);
    if (next.x != previous.x) color[index] = next.x;
    if (next.y != previous.y) depth[index] = next.y;
    endInvocationInterlockARB();
#else
    uvec4 rect = bounds(layer);
    samples[sample_index(at, layer, rect)] = src;
#endif
}