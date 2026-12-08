#include "world_pose.glsl"
// These word offsets and the roster are shared with the host indirect ABI.
struct WorldIndirectBlock {
    uvec4 header;
    uvec4 records[768];
};
layout(std430,set=1,binding=3) readonly buffer IndirectInput { WorldIndirectBlock indirect_input; };
layout(std430,set=1,binding=4) readonly buffer IndirectPoses { uint indirect_poses[]; };
layout(std430,set=1,binding=5) readonly buffer IndirectCameras { uint indirect_cameras[]; };
vec4 indirect_pose4(uint i) {
    return uintBitsToFloat(uvec4(indirect_poses[i],indirect_poses[i+1u],indirect_poses[i+2u],indirect_poses[i+3u]));
}

mat4 indirect_pose_matrix(uint i) {
    return mat4(indirect_pose4(i),indirect_pose4(i+4u),indirect_pose4(i+8u),indirect_pose4(i+12u));
}

vec4 indirect_camera4(uint i) {
    return uintBitsToFloat(uvec4(indirect_cameras[i],indirect_cameras[i+1u],indirect_cameras[i+2u],indirect_cameras[i+3u]));
}

mat4 indirect_camera_matrix(uint i) {
    return mat4(indirect_camera4(i),indirect_camera4(i+4u),indirect_camera4(i+8u),indirect_camera4(i+12u));
}

void indirect_load_pose(uvec4 offsets) {
    uint i=offsets.x;
#ifdef AT1_UNLIT_TRIANGLE_ENTRY
    // Rigid HiP projects through the model camera. Leave the billboard,
    // separate camera and clipped-floor records in their resident buffers.
    world_view.rect=indirect_pose4(i);
    world_view.model=indirect_pose_matrix(i+4u);
    world_view.xy_kind=indirect_pose4(i+36u);
    world_view.tint=indirect_pose4(i+40u);
    world_view.uv_transform=indirect_pose4(i+44u);
    world_view.parameters.x=uintBitsToFloat(indirect_poses[i+48u]);
    world_view.metadata_words=indirect_poses[i+51u];
    world_view.floor_info.w=indirect_poses[i+55u];
#else
    world_view=WorldView(indirect_pose4(i),indirect_pose_matrix(i+4u),indirect_pose_matrix(i+20u),
        indirect_pose4(i+36u),indirect_pose4(i+40u),indirect_pose4(i+44u),
        indirect_pose4(i+48u).xyz,indirect_poses[i+51u],
        floatBitsToUint(indirect_pose4(i+52u)));
    uint j=offsets.y;
    world_camera=WorldCamera(indirect_camera_matrix(j),indirect_camera_matrix(j+16u));
#endif
}

