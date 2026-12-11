#version 450
layout(set=0,binding=1) uniform texture2D source_image;
layout(set=0,binding=4) uniform sampler source_sampler;
layout(std140,set=0,binding=7) uniform Tint { vec4 tint; };
layout(location=0) out vec4 color;
void main(){color=texture(sampler2D(source_image,source_sampler),vec2(0.5))*tint;}
