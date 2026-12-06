ivec3 field_blend(ivec3 dst,uint packed_value) {
    ivec3 cs=ivec3(uvec3(packed_value,packed_value>>8u,packed_value>>16u)&uvec3(255u));
    return clamp(dst+(((cs-dst)*int(packed_value>>24u))>>uvec3(7u)),ivec3(0),ivec3(255));
}
