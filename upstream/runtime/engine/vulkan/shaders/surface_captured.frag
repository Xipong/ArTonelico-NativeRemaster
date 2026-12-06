#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0, binding=1) uniform texture2D captured_color;
layout(std140, set=0, binding=2) uniform CaptureChart { vec4 capture_chart; };
layout(location=0) out vec4 color;
void main() {
    vec2 dest = gl_FragCoord.xy / capture_chart.xy;
    float x = (dest.x - 0.5) * (capture_chart.z / capture_chart.w) + 0.5;
    ivec2 size = textureSize(captured_color, 0);
    ivec2 pixel = clamp(ivec2(floor(vec2(x, dest.y) * vec2(size))), ivec2(0), size - ivec2(1));
    color = texelFetch(captured_color, pixel, 0);
}
