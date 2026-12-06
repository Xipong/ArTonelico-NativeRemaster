#version 450
#extension GL_GOOGLE_include_directive : require
#include "solid_vertex.glsl"
void main() {
    uint b = setup_base(setup_index), z = solid_depth(b);
    emit_solid(b,z,sample_depth(z));
}
