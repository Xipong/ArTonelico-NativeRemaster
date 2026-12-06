#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0,binding=7) uniform texture2D dst_tex;
layout(location=0) flat in vec4 fill_color;
layout(location=1) flat in uint integer_depth;
layout(location=0) out vec4 output_color;
layout(location=1) out uint output_depth;
void main() {
    output_color=vec4(fill_color.rgb,texelFetch(dst_tex,ivec2(gl_FragCoord.xy),0).a);
    output_depth=integer_depth;
}
