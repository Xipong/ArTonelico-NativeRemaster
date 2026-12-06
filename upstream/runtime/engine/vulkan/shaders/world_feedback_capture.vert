#version 450
#extension GL_GOOGLE_include_directive : require
#define PARTICLE_VERTEX false
#define FIELD_VERTEX false
#define QMAP_BILLBOARD false
#include "world_vertex.glsl"
layout(location=0) in uint source_index;
layout(std140,set=0,binding=2) uniform PoseUniform { WorldView world_view_uniform; };
layout(std140,set=1,binding=2) uniform CameraUniform { WorldCamera world_camera_uniform; };
void main() {
    world_setup_base=0u;
    world_view=world_view_uniform;
    world_camera=world_camera_uniform;
    uint vertex=uint(gl_VertexIndex);
    RasterVertex value=world_vertex_output(WorldIndex(source_index),0u,vertex,true);
    value.field_index=vertex/3u;
    emit_raster_vertex(value);
}
