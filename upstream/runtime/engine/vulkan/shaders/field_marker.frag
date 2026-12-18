#version 450
layout(location=0) in vec2 uv;
layout(location=0) out vec4 output_color;

// A luminous ring with a gold lozenge at the exact floor pick. A dark
// keyline keeps both readable on bright and dark terrain at window scale.
void main() {
    vec2 p = abs(uv * 2.0 - 1.0);
    float aa = fwidth(uv.x);
    float rim = abs(length(p) - 0.65) - 0.075;
    float gem = (p.x + p.y - 0.28) * 0.707107;
    vec2 tick = vec2(min(p.x,p.y), max(p.x,p.y) - 0.76);
    float mark = min(min(rim,gem), max(tick.x - 0.045, abs(tick.y) - 0.14));
    float edge = smoothstep(-aa,aa,mark);
    float alpha = 1.0 - smoothstep(0.083-aa,0.083+aa,mark);
    vec3 ink = gem < rim ? vec3(1.0,0.83,0.36) : vec3(0.53,1.0,0.98);
    output_color = vec4(mix(ink,vec3(0.04,0.11,0.18),edge),alpha);
}
