#version 450
layout(location=0) flat in float tone;
layout(location=0) out vec4 color;
void main(){color=vec4(tone,1.0,0,1);}
