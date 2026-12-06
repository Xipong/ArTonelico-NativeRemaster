#version 450
#extension GL_GOOGLE_include_directive : require
#include "screen_vertex.glsl"
void main() { screen_vertex(depth,0u); }
