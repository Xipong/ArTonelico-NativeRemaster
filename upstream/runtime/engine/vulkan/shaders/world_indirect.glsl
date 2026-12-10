#include "world_indirect_pose.glsl"
layout(local_size_x=64) in;
const uint WORLD_INDIRECT_LIMIT=128u;
struct WorldIndirectOutput {
    uvec4 draws[WORLD_INDIRECT_LIMIT];
    uvec4 counts[WORLD_INDIRECT_LIMIT];
    uint roster[WORLD_INDIRECT_LIMIT];
};
layout(std430,set=0,binding=12) writeonly buffer IndirectOutput { WorldIndirectOutput indirect_output[]; };
#if AT1_WORLD_INDIRECT_CULL
struct WorldIndirectCandidate {
    vec4 low; vec4 high; uvec4 scissor; uvec4 geometry; uvec4 offsets;
};
WorldIndirectCandidate indirect_candidate(uint index) {
    uint i=indirect_input.header.w+4u*index;
    return WorldIndirectCandidate(uintBitsToFloat(indirect_input.records[i]),
        uintBitsToFloat(indirect_input.records[i+1u]),indirect_input.records[i+2u],
        indirect_input.records[i+3u],indirect_input.records[index]);
}

mat4 indirect_abs_matrix(mat4 m) {
    return mat4(abs(m[0]),abs(m[1]),abs(m[2]),abs(m[3]));
}

bool indirect_visible(WorldIndirectCandidate candidate) {
    if (candidate.geometry.w==0u) {return true;}
    indirect_load_pose(candidate.offsets);
    precise vec3 box_lo=candidate.low.xyz;
    precise vec3 box_hi=candidate.high.xyz;
    if (!all(lessThanEqual(box_lo,box_hi)) || !all(lessThan(abs(box_lo),vec3(1e20))) || !all(lessThan(abs(box_hi),vec3(1e20)))) {return true;}
    precise mat4 model=world_view.model;
    bool billboard=(uint(world_view.xy_kind.z)&1u)==0u;
    bool separate=billboard || world_view.floor_info.y!=0u;
    precise mat4 chart;
    const bool precomposed=world_has_field_chart();
    if (precomposed) {
        chart=world_view.billboard;
    } else if (billboard) {
        precise mat4 basis=world_view.billboard;
        basis[3]=model_product(world_camera.view,basis[3]);
        chart=model_compose(world_camera.projection,basis);
    } else if (separate) {
        chart=model_compose(world_camera.projection,world_camera.view);
    } else {
        chart=model_compose(world_camera.projection,model_compose(world_camera.view,model));
    }
    precise vec2 logical=world_view.rect.xy;
    precise vec2 physical=vec2(world_view.parameters.y,world_view.rect.z);
    if (!all(greaterThan(logical,vec2(0.0))) || !all(greaterThan(physical,vec2(0.0))) || !(world_view.rect.w>0.0)) {return true;}
    precise vec4 scissor=vec4(candidate.scissor);
    precise vec2 start=scissor.xy*logical/physical;
    precise vec2 end=(scissor.xy+scissor.zw)*logical/physical;
    precise vec4 first=vec4(box_lo,1.0);
    if(separate) {first=model_product(model,first);}
    precise vec4 first_clip=model_product(chart,first);
    // One interior corner clears all four exclusion planes. The uncertainty
    // envelope only expands its footprint; invalid charts are kept as well.
    if(first_clip.w>0.0) {
        precise vec2 point=world_aperture((trunc((first_clip.xy/first_clip.w)*16.0)-world_view.xy_kind.xy)/16.0);
        if(all(greaterThanEqual(point,start)) && all(lessThanEqual(point,end))) {return true;}
    }
    precise mat4 magnitude_model=indirect_abs_matrix(model);
    precise mat4 magnitude_chart;
    if (precomposed) {
        // Raster consumes these exact stored coefficients, so the error
        // envelope only has to bound the remaining vertex products.
        magnitude_chart=indirect_abs_matrix(chart);
    } else {
        precise mat4 magnitude_view=indirect_abs_matrix(world_camera.view);
        precise mat4 magnitude_projection=indirect_abs_matrix(world_camera.projection);
        if (billboard) {
            precise mat4 basis=indirect_abs_matrix(world_view.billboard);
            basis[3]=model_product(magnitude_view,basis[3]);
            magnitude_chart=model_compose(magnitude_projection,basis);
        } else if (separate) {
            magnitude_chart=model_compose(magnitude_projection,magnitude_view);
        } else {
            magnitude_chart=model_compose(magnitude_projection,model_compose(magnitude_view,magnitude_model));
        }
    }
    bvec4 outside=bvec4(true);
    // The upper and lower faces of a flat mesh have the same corners.
    uint corners=(box_lo.z==box_hi.z?4u:8u);
    for (uint corner=0u;corner<corners;corner++) {
        precise vec4 local=vec4(mix(box_lo,box_hi,notEqual((uvec3(corner)&uvec3(1u,2u,4u)),uvec3(0u))),1.0);
        precise vec4 clip=first_clip;
        if(corner!=0u) {
            precise vec4 transformed=local;
            if(separate) {transformed=model_product(model,local);}
            clip=model_product(chart,transformed);
        }
        precise vec4 transformed_magnitude=abs(local);
        if(separate) {transformed_magnitude=model_product(magnitude_model,transformed_magnitude);}
        precise vec4 magnitude=model_product(magnitude_chart,transformed_magnitude);
        // The large error envelope includes matrix composition, translation,
        // truncation and the native raster chart. Do not divide at the pole.
        precise vec4 error=magnitude*0.000244140625+vec4(0.000001);
        if (!all(lessThan(abs(clip),vec4(1e20))) || !all(lessThan(error,vec4(1e20))) || !(clip.w>2.0*error.w)) {return true;}
        precise vec2 projected=clip.xy/clip.w;
        precise vec2 uncertainty=(error.xy+abs(projected)*error.w)/(clip.w-error.w);
        precise vec2 point=world_aperture((trunc(projected*16.0)-world_view.xy_kind.xy)/16.0);
        precise vec2 padding=uncertainty*vec2(world_view.rect.w,1.0)+vec2(2.0);
        if (!all(lessThan(abs(point),vec2(1e20))) || !all(lessThan(padding,vec2(1e20)))) {return true;}
        outside=bvec4(outside.x && point.x+padding.x<start.x,outside.y && point.y+padding.y<start.y,
            outside.z && point.x-padding.x>end.x,outside.w && point.y-padding.y>end.y);
        // Each remaining corner can only clear another exclusion plane.
        if (!any(outside)) {return true;}
    }
    return false;
}
#endif

void main() {
    uint bucket=gl_GlobalInvocationID.x;
    if (bucket>=indirect_input.header.x) return;
    uint block=indirect_input.header.y;
    uvec4 range=indirect_input.records[indirect_input.header.z+bucket];
    uint draws=0u,visible=0u;
    uvec4 draw=uvec4(0u);
    for (uint n=0u;n<range.y;n++) {
        uint index=range.x+n;
#if AT1_WORLD_INDIRECT_CULL
        WorldIndirectCandidate candidate=indirect_candidate(index);
        if (!indirect_visible(candidate)) continue;
        uvec4 geometry=candidate.geometry;
#else
        uvec4 geometry=indirect_input.records[indirect_input.header.w+index];
#endif
        uint instance=range.x+visible;
        indirect_output[block].roster[instance]=index;
        if (draw.y>0u && draw.x==geometry.x && draw.z==geometry.y) {
            draw.y++;
        } else {
            if (draw.y>0u) {
                indirect_output[block].draws[range.x+draws]=draw;
                draws++;
            }
            draw=uvec4(geometry.x,1u,geometry.y,instance);
        }
        visible++;
    }
    if (draw.y>0u) {
        indirect_output[block].draws[range.x+draws]=draw;
        draws++;
    }
    // Both indirect-count and fixed-count devices use the same roster.
    for (uint n=draws;n<range.z;n++) indirect_output[block].draws[range.x+n]=uvec4(0u);
    indirect_output[block].counts[bucket]=uvec4(draws,visible,range.x,0u);
}
