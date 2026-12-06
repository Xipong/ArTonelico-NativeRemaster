#version 450
#extension GL_GOOGLE_include_directive : require
#include "blit_uniform.glsl"
layout(location=0) out vec2 first_uv;
layout(location=1) out vec2 pixel;
layout(location=2) flat out uint period_mask;
layout(location=3) flat out float unit;
void main() {
    uint i = uint(gl_VertexIndex);
    vec2 p = vec2(float((i << 1u) & 2u), float(i & 2u));
    gl_Position = vec4(p.x * 2.0 - 1.0, 1.0 - p.y * 2.0, 0.0, 1.0);
    vec2 uv = vec2(p.x, 1.0-p.y);
    uint period = blit.resolve_mode == RESOLVE_EXACT_THREE_TWO ? 2u : 4u;
    first_uv = uv - 0.5 / vec2(blit.width, blit.height);
    pixel = uv * vec2(blit.out_width, blit.out_height);
    period_mask = period - 1u;
    unit = 1.0 / float(period + 1u);
}
