#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set=0,binding=0) uniform texture2D source_image;
layout(location=0) out vec4 color;
void main(){color=texelFetch(source_image,ivec2(gl_FragCoord.xy),0);}
