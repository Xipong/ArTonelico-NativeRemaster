#version 450
const vec2 positions[3]=vec2[3](vec2(-1,1),vec2(3,1),vec2(-1,-3));
layout(location=0) flat out float tone;
void main(){gl_Position=vec4(positions[gl_VertexIndex],0,1);tone=0.0;}
