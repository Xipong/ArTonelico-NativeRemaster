#version 450
layout(std430, set=0, binding=2) readonly buffer Projection {
    ivec4 x_projection, y_projection;
    uvec4 image;
} projection;
layout(location=0) flat out ivec4 x_axis;
layout(location=1) flat out ivec4 y_axis;
layout(location=2) flat out uvec4 source_chart;
void main() {
    const vec2 positions[3] = vec2[3](vec2(-1, 1), vec2(3, 1), vec2(-1, -3));
    gl_Position = vec4(positions[gl_VertexIndex], 0, 1);
    x_axis=projection.x_projection;
    y_axis=projection.y_projection;
    source_chart=projection.image;
}
