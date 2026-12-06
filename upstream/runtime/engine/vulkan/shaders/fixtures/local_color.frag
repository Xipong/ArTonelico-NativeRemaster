#version 450
layout(input_attachment_index=0,set=0,binding=0) uniform subpassInput attachment;
layout(location=0) out vec4 color;
void main(){uvec4 previous=uvec4(roundEven(subpassLoad(attachment)*255.0));color=vec4(previous+uvec4(3,5,7,1))/255.0;}
