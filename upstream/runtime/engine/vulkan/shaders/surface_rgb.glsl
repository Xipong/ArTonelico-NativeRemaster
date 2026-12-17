// The chart is lossless at destination pixel centers. An axis that cannot
// be expressed by a fixed-point affine map uses its exact coordinate table.
layout(std430, set=0, binding=2) readonly buffer Projection {
    ivec4 x_projection, y_projection;
    uvec4 image;
    int table[];
} projection;
layout(location=0) flat in ivec4 x_axis;
layout(location=1) flat in ivec4 y_axis;
layout(location=2) flat in uvec4 source_chart;
layout(location=0) out vec4 color;
int coordinate(int p, ivec4 axis) {
    if (axis.z < 0) return projection.table[axis.w + p];
    return (p * axis.x + axis.y) >> axis.z;
}
uvec3 backdrop_edge(int column, int row, vec2 chart) {
    int y = (source_chart.z & 0x80000000u) != 0u ? projection.table[int(source_chart.x) + row] : row;
    return read_rgb8(ivec2(column, y), source_chart.x);
}
#include "backdrop_surround.glsl"
void main() {
    int x = coordinate(int(gl_FragCoord.x), x_axis);
    int y = clamp(coordinate(int(gl_FragCoord.y), y_axis), 0, int(source_chart.y) - 1);
    int width = int(source_chart.x);
    int column = clamp(x, 0, width - 1);
    ivec2 source_pixel = ivec2(column, y);
    if ((source_chart.z & 0x80000000u) != 0u) {
        source_pixel = ivec2(projection.table[column], projection.table[width + y]);
    }
    uint fade = source_chart.z & 255u;
    if (uint(x) < source_chart.x || fade == 0u) {
        color = read_rgb(source_pixel, source_chart.x);
    } else {
        uint value = source_chart.w;
        uint weight = min(uint(max(-x-1,x-width)), fade);
        if (weight == fade) {
            color = unpackUnorm4x8(value);
        } else {
            uvec3 surround = uvec3(value, value >> 8u, value >> 16u) & uvec3(255u);
            uvec3 rgb = read_rgb8(source_pixel, source_chart.x);
            rgb = backdrop_surround(rgb, source_pixel.x, y, int(source_chart.y), vec2(0), weight, fade, surround);
            color = vec4(vec3(rgb) / 255.0, 0.0);
        }
    }
    // A logical backdrop band is itself a PSMCT24 texture. Its decoded
    // alpha is an input to filtering and to the later GS color operation.
    if ((source_chart.z & 0x40000000u) != 0u) {
        uint alpha=(source_chart.z>>8u)&255u;
        if ((source_chart.z&65536u)!=0u && all(equal(color.rgb,vec3(0.0)))) alpha=0u;
        color.a=float(alpha)/255.0;
    }

}
