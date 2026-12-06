#version 450
#extension GL_GOOGLE_include_directive : require
#define PARTICLE_VERTEX false
#define FIELD_VERTEX false
#define QMAP_BILLBOARD false
#include "world_vertex.glsl"
layout(location=0) in uint source_index;
#include "world_indirect_pose.glsl"
layout(location=1) in uint candidate_id;
void main() {
    uvec4 instance=indirect_input.records[candidate_id];
    indirect_load_pose(instance);
    world_setup_base=instance.z;
    RasterVertex result=world_vertex_output(WorldIndex(source_index),instance.w,uint(gl_VertexIndex),true);
    result.si|=WORLD_SETUP_WORDS|world_setup_base;
    emit_raster_vertex(result);
}
