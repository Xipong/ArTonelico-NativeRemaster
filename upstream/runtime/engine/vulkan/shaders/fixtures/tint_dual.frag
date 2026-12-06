#version 450
layout(location=0) flat in uint valid;
layout(std140,set=0,binding=3) uniform Tint { vec4 tint; };
layout(location=0,index=0) out vec4 color;
layout(location=0,index=1) out vec4 weight;
void main(){color=valid!=0u?tint:vec4(0.0);weight=vec4(0.25);}
