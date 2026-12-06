#version 450
#extension GL_GOOGLE_include_directive : require
#include "material_fragment.glsl"
layout(location=0) out vec4 output_color;
void main() { output_color = source_color(); }
