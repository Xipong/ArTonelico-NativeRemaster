layout(location=0) out vec2 v_uv;
layout(location=1) out vec4 v_tint;
layout(location=2) flat out uint v_alpha_test;
void emit_vertex(vec4 position, vec2 uv, vec4 tint, uint alpha_test) {
    gl_Position = vec4(position.x, -position.y, position.zw);
    v_uv = uv;
    v_tint = tint;
    v_alpha_test = alpha_test;
}
