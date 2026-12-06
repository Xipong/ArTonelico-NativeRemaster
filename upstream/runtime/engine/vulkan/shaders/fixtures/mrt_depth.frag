#version 450
layout(location=0) out vec4 color;
layout(location=1) out uint word;
void main(){color=vec4(1,0,0,1);word=0x1234abcdu;gl_FragDepth=0.5;}
