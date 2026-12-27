#version 450
#extension GL_GOOGLE_include_directive : require
#include "material_vertex.glsl"
layout(location=0) in vec3 local_position;
layout(location=1) in vec2 uv;
layout(location=2) in vec4 tint;
struct Transform {mat4 object_to_clip; vec4 viewport; vec4 depth;};
layout(std140,set=2,binding=0) uniform ModelState {
    Transform left, right;
    vec4 sample_time;
} model;

// Preserve the authored order of operations at both author ticks. In particular,
// composing viewport with the matrix first would change depth at shared edges.
vec4 project(Transform pose) {
    mat4 m=pose.object_to_clip;
    precise vec4 p=m[0]*local_position.x+m[1]*local_position.y+m[2]*local_position.z+m[3];
    precise vec2 xy=p.xy*pose.viewport.xy+p.w*pose.viewport.zw;
    // Hardware division may use a rounded reciprocal. Correct its residual
    // before comparing coplanar road decals against the depth attachment.
    precise float numerator=p.z*pose.depth.x+p.w*pose.depth.y;
    precise float q=numerator/pose.depth.z;
    precise float residual=fma(-q,pose.depth.z,numerator);
    precise float z=fma(residual,1./pose.depth.z,q);
    return vec4(xy,z,p.w);
}
void main() {
    precise vec4 position=project(model.left);
    float t=model.sample_time.x;
    if(t>0.) {
        precise vec4 b=project(model.right);
        // Match std::lerp at zero crossings as well as within a half-space.
        bvec4 crosses=notEqual(greaterThan(position,vec4(0)),greaterThan(b,vec4(0)));
        for(int i=0;i<4;i++) {
            if(position[i]==b[i])continue;
            if(crosses[i] || position[i]==0. || b[i]==0.)position[i]=t*b[i]+(1.-t)*position[i];
            else position[i]=position[i]+t*(b[i]-position[i]);
        }
    }
    emit_vertex(position,uv,tint,uint(gl_InstanceIndex));
}
