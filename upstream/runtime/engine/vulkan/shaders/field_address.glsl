layout(std430,set=1,binding=0) readonly buffer FieldMeta { uvec4 field_meta[]; };

uint field_address(uint shape,uvec2 at) {
    uvec4 r=field_meta[2u+2u*shape];
    uvec2 p=at-r.xy;
    if(any(greaterThanEqual(p,r.zw))) return 0xffffffffu;
    return field_meta[3u+2u*shape].x+p.y*r.z+p.x;
}
