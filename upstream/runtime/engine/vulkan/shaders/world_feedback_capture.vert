#version 450
#extension GL_GOOGLE_include_directive : require
// The ordered gather consumes only rigid HiP triangle lists, strips and fans.
// WorldSnapshotProjection admits their exact model and pose before recording.
#define AT1_RIGID_MODEL_TRIANGLES true
#define MODEL_VERTEX true
#define PARTICLE_VERTEX false
#define FIELD_VERTEX false
#define QMAP_BILLBOARD false
#include "world_vertex.glsl"
layout(location=0) in uint source_index;
layout(std140,set=0,binding=2) uniform PoseUniform { WorldView world_view_uniform; };
void main() {
    world_setup_base=0u;
    world_view=world_view_uniform;
    uint vertex=uint(gl_VertexIndex);
    RasterVertex value=world_vertex_output(WorldIndex(source_index),0u,vertex,true);
    value.field_index=vertex/3u;
    emit_raster_vertex(value);
}
