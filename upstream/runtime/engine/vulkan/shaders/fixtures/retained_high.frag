#version 450
layout(std140,set=1,binding=0) uniform Tint { vec4 tint; };
layout(push_constant) uniform Material { uvec4 words[4]; } material;
layout(location=0) out vec4 color;
void main(){color=vec4(tint.r,tint.g,float(material.words[0].x)/255.0,tint.a);}
