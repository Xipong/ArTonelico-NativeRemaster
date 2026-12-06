layout(std430,set=1,binding=0) readonly buffer FieldMeta { uvec4 field_meta[]; };
layout(std430,set=1,binding=1) readonly buffer FieldSamples { uint field_samples[]; };
layout(rgba8,set=0,binding=9) uniform image2D field_live_color;

uint field_address(uint shape,uvec2 at) {
    uvec4 r=field_meta[2u+2u*shape];
    uvec2 p=at-r.xy;
    if(any(greaterThanEqual(p,r.zw))) return 0xffffffffu;
    return field_meta[3u+2u*shape].x+p.y*r.z+p.x;
}
ivec3 field_blend(ivec3 dst,uint packed_value) {
    ivec3 cs=ivec3(uvec3(packed_value,packed_value>>8u,packed_value>>16u)&uvec3(255u));
    return clamp(dst+(((cs-dst)*int(packed_value>>24u))>>uvec3(7u)),ivec3(0),ivec3(255));
}
// Each invocation owns one pixel for the entire ordered fold. The frame
// format decides whether its high byte is preserved or written by each hit.
uint fold_field(uvec2 at,uint initial_z) {
    ivec3 rgb=ivec3(0);
    float dst_alpha=0.0;
    uint z=initial_z&0xffffu;
    bool color_written=false, depth_written=false;
    for(uint i=0u;i<field_meta[0].x;i++) {
        uint addr=field_address(i,at);
        if(addr==0xffffffffu) continue;
        uint depth_and_gate=field_samples[addr];
        uint source_z=depth_and_gate&0xffffu;
        if(depth_and_gate==0u || source_z<z) continue;
        if((depth_and_gate&65536u)!=0u) {
            uint packed_value=field_samples[uint(field_samples.length())/2u+addr];
            if(!color_written) {
                color_written=true;
                vec4 previous=imageLoad(field_live_color,ivec2(at));
                rgb=ivec3(roundEven(previous.rgb*255.0));
                dst_alpha=previous.a;
            }
            rgb=field_blend(rgb,packed_value);
            if(field_meta[0].z!=0u) dst_alpha=float(packed_value>>24u)/255.0;
        }
        // Zero alpha at reference zero still owns its passing depth write.
        if((depth_and_gate&131072u)!=0u) { z=source_z; depth_written=true; }
    }
    if(color_written) imageStore(field_live_color,ivec2(at),vec4(vec3(rgb)/255.0,dst_alpha));
    return depth_written ? z|0x10000u : 0u;
}
