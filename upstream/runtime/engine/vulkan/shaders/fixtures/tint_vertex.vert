#version 450
layout(location=0) in vec2 position;
layout(location=0) flat out uint valid;
void main(){gl_Position=vec4(position.x,-position.y,0.5,1.0);valid=(gl_VertexIndex>=3&&gl_InstanceIndex==5)?1u:0u;}
