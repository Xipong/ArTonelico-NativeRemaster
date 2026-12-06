#version 450
#extension GL_GOOGLE_include_directive : require
#include "solid_vertex.glsl"
void main() {
    uint b = setup_base(setup_index);
    emit_solid(b,solid_depth(b),raster_z);
}
