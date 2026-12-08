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
#ifdef AT1_UNLIT_TRIANGLE_ENTRY
    emit_raster_vertex(unlit_model_triangle(source_index,uint(gl_VertexIndex),0u));
#else
    emit_raster_vertex(world_vertex_output(WorldIndex(source_index),AT1_MODEL_TRIANGLES ? 0u : uint(gl_InstanceIndex),uint(gl_VertexIndex),true));
#endif
}
