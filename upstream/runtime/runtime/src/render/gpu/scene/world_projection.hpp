#pragma once

#include "bindings.hpp"

namespace ps2::renderer::gpu::hw::live {

inline raster::Viewport world_viewport(const WorldUniform &state) {
    return {{state.rect[0],state.rect[1]},{state.parameters[1],state.rect[2]},
            {state.xy_kind[0],state.xy_kind[1]},state.rect[3]};
}

inline raster::FieldTransform world_field_transform(const WorldUniform &state,const scene_source::Camera &camera) {
    return {state.model,camera.view,camera.projection,(unsigned(state.xy_kind[2])&1u) ? nullptr : &state.billboard};
}

inline raster::ModelTransform world_model_transform(const WorldUniform &state,const WorldModelUniform &model) {
    const auto id=model.info[0];
    return {state.model,model.camera,model.clip,id!=0,id==1 || id==2 || id==3 || id==6 || id==9};
}

inline bool supports_world_projection(const WorldUniform &state) {
    return state.xy_kind[3]==0 && !state.parameters[2] && !state.floor_info[0] &&
        raster::bounded(state.xy_kind) && world_viewport(state).valid();
}

inline bool supports_model_projection(const WorldUniform &state,const WorldModelUniform &model) {
    // Program 5 deforms position. Program 4 clips against a preceding shape.
    const auto id=model.info[0];
    return id<=11 && id!=4 && id!=5 && world_model_transform(state,model).valid();
}

inline auto world_positions(const scene_source::WorldGeometry &source) {
    return [&source](unsigned i) {return source.vertex(i).local;};
}

inline bool outside_bounded_model_clip(const WorldMesh &mesh,const WorldUniform &state,
        const WorldModelUniform &model,scene_snapshot_batch::Rect full) {
    if(!mesh.finite_depth_positions)return false;
    const auto endpoints=mesh.arity==6 ? mesh.line_clip.verified(mesh.count) : std::span<const scene_source::Vector>{};
    return raster::Projection::outside_model_clip(mesh.bounds,world_model_transform(state,model),
        full,world_viewport(state),endpoints,mesh.line_clip.strip);
}

inline scene_snapshot_batch::Rect rigid_triangle_footprint(const scene_source::Matrix &chart,
        const scene_source::Vector &clip,scene_snapshot_batch::Rect full,const raster::Viewport &vp,
        const raster::Bounds &bounds) {
    // Test the local scissor planes before projecting the box to raster XY.
    // They require positive accepted W and at least one enabled HiP clip axis.
    if (clip[2]>std::abs(clip[3]) && (clip[0]!=0.f || clip[1]!=0.f) &&
        raster::Projection::outside_clipped_scissor(chart,clip,full,vp,bounds)) return {};
    return raster::Projection(chart).rigid_bounds(full,vp,bounds);
}

inline scene_snapshot_batch::Rect world_sample_bounds(const WorldInstance &node,const WorldUniform &state,
        const scene_source::Camera &camera,raster::BoundsUse use=raster::BoundsUse::raster) {
    const auto &s=node.scissor;
    return raster::sample_bounds({s[0],s[1],s[2],s[3]},world_viewport(state),node.mesh->bounds,
        world_field_transform(state,camera),use);
}

} // namespace ps2::renderer::gpu::hw::live
