#version 450
layout(location=0) out vec2 uv;
void main() {
    uint i = uint(gl_VertexIndex);
    vec2 p = vec2(float((i << 1u) & 2u), float(i & 2u));
    gl_Position = vec4(p.x * 2.0 - 1.0, 1.0 - p.y * 2.0, 0.0, 1.0);
    uv = vec2(p.x, 1.0-p.y);
}
