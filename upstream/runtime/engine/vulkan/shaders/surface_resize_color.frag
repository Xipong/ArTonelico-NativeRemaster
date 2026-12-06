#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0, binding=0) uniform texture2D source_color;
layout(location=0) out vec4 color;
layout(std140, set=0, binding=3) uniform Charts {
    vec4 source; vec4 destination; vec4 depth;
} chart;

ivec2 source_pixel(vec2 position, vec4 plane) {
    vec2 destination = position / chart.destination.xy;
    float canonical = (destination.x - 0.5 * (1.0 - chart.destination.z)) / chart.destination.z;
    vec2 source = vec2(plane.z * canonical + 0.5 * (1.0 - plane.z), destination.y);
    return clamp(ivec2(floor(source * plane.xy)), ivec2(0), ivec2(plane.xy) - ivec2(1));
}

void main() {
    color = texelFetch(source_color, source_pixel(gl_FragCoord.xy, chart.source), 0);
}
