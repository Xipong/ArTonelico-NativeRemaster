#version 450
#extension GL_GOOGLE_include_directive : require
#include "material_vertex.glsl"
layout(location=0) in vec3 xyz;
layout(location=1) in vec2 uv;
layout(location=2) in vec4 tint;
layout(location=3) in float w;
void main() {
    emit_vertex(vec4(xyz,w),uv,tint,uint(gl_InstanceIndex));
}
