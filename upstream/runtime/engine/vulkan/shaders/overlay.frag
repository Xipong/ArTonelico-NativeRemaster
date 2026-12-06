#version 450
layout(std430,set=0,binding=0) readonly buffer Pixels { uint pixels[]; };
layout(std140,set=0,binding=1) uniform Rect { uint x; uint y; uint width; uint height; } rect;
layout(location=0) out vec4 output_color;
void main() {
    uint x = min(uint(max(gl_FragCoord.x-float(rect.x),0.0)),rect.width-1u);
    uint y = min(uint(max(gl_FragCoord.y-float(rect.y),0.0)),rect.height-1u);
    output_color = unpackUnorm4x8(pixels[y*rect.width+x]);
}
