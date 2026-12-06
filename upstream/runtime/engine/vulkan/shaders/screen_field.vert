#version 450
#extension GL_GOOGLE_include_directive : require
#include "screen_vertex.glsl"
void main() { screen_vertex(0.5,uint(gl_InstanceIndex)); }
