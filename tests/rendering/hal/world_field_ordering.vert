#version 450
#extension GL_GOOGLE_include_directive : require
#define FIELD_VERTEX
#include "world_field_ordering.glsl"

layout(location = 0) flat out uint layer;
void main() {
    layer = uint(gl_InstanceIndex);
    uvec4 rect = bounds(layer);
    uint vertex = uint(gl_VertexIndex);
    uvec2 corner = uvec2(vertex == 1u || vertex == 3u, vertex >= 2u);
    vec2 at = vec2(rect.xy + corner * rect.zw);
    gl_Position = vec4(at * 2.0 / vec2(width, height) - 1.0, 0.0, 1.0);
}