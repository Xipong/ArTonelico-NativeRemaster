#version 450
#extension GL_GOOGLE_include_directive : require
#define PARTICLE_VERTEX false
#define FIELD_VERTEX true
#define QMAP_BILLBOARD true
#define AT1_COVERED_FIELD
#include "world_vertex.glsl"
layout(location=0) in uint source_index;
layout(std140,set=0,binding=2) uniform PoseUniform { WorldView world_view_uniform; };
layout(std140,set=1,binding=2) uniform CameraUniform { WorldCamera world_camera_uniform; };
void main() {
    world_setup_base=0u;
    world_view=world_view_uniform;
    world_camera=world_camera_uniform;
    if(world_view.parameters.z>=0.0)qmap_chart=world_billboard_chart();
    emit_raster_vertex(world_vertex_output(WorldIndex(source_index),0u,uint(gl_VertexIndex),true));
}
