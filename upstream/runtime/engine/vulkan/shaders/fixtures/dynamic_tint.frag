#version 450
layout(std140,set=0,binding=0) uniform Tint { vec4 tint; };
layout(location=0) out vec4 color;
void main(){color=tint;}
