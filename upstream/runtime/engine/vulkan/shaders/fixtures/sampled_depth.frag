#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(early_fragment_tests) in;
layout(set=0,binding=0) uniform texture2D source_depth;
layout(location=0) out vec4 color;
void main() {
    float depth=texelFetch(source_depth,ivec2(gl_FragCoord.xy),0).r;
    color=depth==0.25 ? vec4(0,1,0,1) : depth==0.5 ? vec4(1,1,1,1) : vec4(1,0,0,1);
}
