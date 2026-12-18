#version 450
#extension GL_GOOGLE_include_directive : require
#include "world_vertex.glsl"
#ifndef AT1_UNLIT_TRIANGLE_ENTRY
layout(location=0) in uint source_index;
#endif
layout(std140,set=0,binding=2) uniform PoseUniform { WorldView world_view_uniform; };
layout(std140,set=1,binding=2) uniform CameraUniform { WorldCamera world_camera_uniform; };
void main() {
    world_setup_base=0u;
#ifdef AT1_UNLIT_TRIANGLE_ENTRY
    world_view.rect=world_view_uniform.rect;
    world_view.billboard=world_view_uniform.billboard;
    world_view.xy_kind=world_view_uniform.xy_kind;
    world_view.tint=world_view_uniform.tint;
    world_view.uv_transform=world_view_uniform.uv_transform;
    world_view.parameters.x=world_view_uniform.parameters.x;
    world_view.source_count=world_view_uniform.source_count;
    world_view.floor_info.w=world_view_uniform.floor_info.w;
    emit_raster_vertex(unlit_model_triangle(uint(gl_VertexIndex),0u,false,false));
#else
    world_view=world_view_uniform;
    // The packed object chart needs no camera reads. A shared identity
    // chart needs only the certified matrix, not its raw operands.
    if(!world_has_packed_chart()) {
        world_camera.chart_flags=world_camera_uniform.chart_flags;
        if(world_shared_model_axes())
            world_camera.identity_chart=world_camera_uniform.identity_chart;
        if(!world_shared_identity()) {
            world_camera.view=world_camera_uniform.view;
            world_camera.projection=world_camera_uniform.projection;
            if(world_shared_billboard_axes())
                world_camera.projected_axes=world_camera_uniform.projected_axes;
        }
    }
#ifdef AT1_COVERED_FIELD
    if(world_view.parameters.z>=0.0)qmap_chart=world_billboard_chart();
    emit_raster_vertex(world_vertex_output(WorldIndex(source_index),0u,uint(gl_VertexIndex),true));
#else
    emit_raster_vertex(world_vertex_output(WorldIndex(source_index),AT1_MODEL_TRIANGLES ? 0u : uint(gl_InstanceIndex),uint(gl_VertexIndex),true));
#endif
#endif
}
