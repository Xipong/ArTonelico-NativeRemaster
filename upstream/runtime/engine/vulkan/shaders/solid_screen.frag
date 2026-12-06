#version 450
layout(location=0) flat in vec4 fill_color;
layout(location=1) flat in uint integer_depth;
layout(location=0) out vec4 output_color;
layout(location=1) out uint output_depth;
void main() { output_color=fill_color; output_depth=integer_depth; }
