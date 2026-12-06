#version 450
layout(set=0,binding=0) uniform sampler point_sampler;
layout(set=0,binding=2) uniform texture2D native_scene;
layout(location=0) out vec4 output_color;
layout(location=0) in vec2 uv;
// Equal extents map each viewport pixel centre to its retained texel.
void main() {
    output_color = vec4(textureLod(sampler2D(native_scene, point_sampler), uv, 0.0).rgb, 1.0);
}
