#include "world_pose.glsl"
// These word offsets and the roster are shared with the host indirect ABI.
struct WorldIndirectBlock {
    uvec4 header;
    uvec4 records[768];
};
layout(std430,set=1,binding=3) readonly buffer IndirectInput { WorldIndirectBlock indirect_input; };
// Both WorldUniform and WorldRasterCameraUniform consist of complete vec4s.
// Their page strides and replay slices preserve the 16-byte alignment.
layout(std430,set=1,binding=4) readonly buffer IndirectPoses { uvec4 indirect_poses[]; };
layout(std430,set=1,binding=5) readonly buffer IndirectCameras { uvec4 indirect_cameras[]; };
vec4 indirect_pose4(uint i) { return uintBitsToFloat(indirect_poses[i]); }

mat4 indirect_pose_matrix(uint i) {
    return mat4(indirect_pose4(i),indirect_pose4(i+1u),indirect_pose4(i+2u),indirect_pose4(i+3u));
}

mat4 indirect_camera_matrix(uint i) {
    return mat4(uintBitsToFloat(indirect_cameras[i]),uintBitsToFloat(indirect_cameras[i+1u]),
        uintBitsToFloat(indirect_cameras[i+2u]),uintBitsToFloat(indirect_cameras[i+3u]));
}

void indirect_load_pose(uvec4 offsets) {
    uint i=offsets.x/4u;
#ifdef AT1_UNLIT_TRIANGLE_ENTRY
    // An object-specific sampled chart uses the spare billboard slot.
    world_view.rect=indirect_pose4(i);
    world_view.billboard=indirect_pose_matrix(i+5u);
    world_view.xy_kind=indirect_pose4(i+9u);
    world_view.tint=indirect_pose4(i+10u);
    world_view.uv_transform=indirect_pose4(i+11u);
    world_view.parameters.x=uintBitsToFloat(indirect_poses[i+12u].x);
    world_view.source_count=indirect_poses[i+12u].w;
    world_view.floor_info.w=indirect_poses[i+13u].w;
#elif defined(AT1_FIELD_PANORAMA_ONLY)
    // The panorama owner already projected all four corners. Neither the
    // original model nor the camera contributes to this signed edge chart.
    world_view.rect=indirect_pose4(i);
    world_view.billboard=indirect_pose_matrix(i+5u);
    world_view.tint=indirect_pose4(i+10u);
    world_view.uv_transform=indirect_pose4(i+11u);
    world_view.parameters=indirect_pose4(i+12u).xyz;
    world_view.source_count=indirect_poses[i+12u].w;
    world_view.floor_info.w=indirect_poses[i+13u].w;
#elif defined(AT1_FIELD_FLOOR_ONLY)
    // Floor corners already include their owned local/model transform.
    // The clipped fan reads only the regular view/projection, never a
    // packed affine chart or a shareable identity model.
    world_view.rect=indirect_pose4(i);
    world_view.xy_kind=indirect_pose4(i+9u);
    world_view.tint=indirect_pose4(i+10u);
    world_view.uv_transform=indirect_pose4(i+11u);
    world_view.parameters.x=indirect_pose4(i+12u).x;
    world_view.floor_info.z=indirect_poses[i+13u].z;
    uint j=offsets.y/4u;
    world_camera.view=indirect_camera_matrix(j);
    world_camera.projection=indirect_camera_matrix(j+4u);
#else
    world_view=WorldView(indirect_pose4(i),indirect_pose_matrix(i+1u),indirect_pose_matrix(i+5u),
        indirect_pose4(i+9u),indirect_pose4(i+10u),indirect_pose4(i+11u),
        indirect_pose4(i+12u).xyz,indirect_poses[i+12u].w,
        floatBitsToUint(indirect_pose4(i+13u)));
    if(world_has_packed_chart()) return;
    uint j=offsets.y/4u;
    world_camera.chart_flags=indirect_cameras[j+15u];
    if(world_shared_model_axes()) world_camera.identity_chart=indirect_camera_matrix(j+8u);
    if(world_shared_identity()) return;
    world_camera.view=indirect_camera_matrix(j);
    world_camera.projection=indirect_camera_matrix(j+4u);
    if(world_shared_billboard_axes())
        world_camera.projected_axes=mat3x4(uintBitsToFloat(indirect_cameras[j+12u]),
            uintBitsToFloat(indirect_cameras[j+13u]),uintBitsToFloat(indirect_cameras[j+14u]));
#endif
}

