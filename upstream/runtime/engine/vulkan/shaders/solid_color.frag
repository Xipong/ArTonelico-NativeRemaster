#version 450
layout(location=0) flat in vec4 fill_color;
layout(location=0) out vec4 output_color;
void main() { output_color=fill_color; }
