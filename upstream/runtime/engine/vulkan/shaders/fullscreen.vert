#version 450
// Positive Vulkan viewport height; native coordinates already match the
// framebuffer. Preserve the previous triangle winding and coverage.
void main() {
    const vec2 positions[3] = vec2[3](vec2(-1, 1), vec2(3, 1), vec2(-1, -3));
    gl_Position = vec4(positions[gl_VertexIndex], 0, 1);
}
