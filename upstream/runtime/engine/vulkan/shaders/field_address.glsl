#ifndef AT1_FIELD_META_SET
#define AT1_FIELD_META_SET 1
#endif
layout(std430,set=AT1_FIELD_META_SET,binding=0) readonly buffer FieldMeta { uvec4 field_meta[]; };
const uint field_sample_epoch_shift=18u;

uint field_address(uint shape,uvec2 at) {
    uvec4 r=field_meta[2u+2u*shape];
    uvec2 p=at-r.xy;
    if(any(greaterThanEqual(p,r.zw))) return 0xffffffffu;
    return field_meta[3u+2u*shape].x+p.y*r.z+p.x;
}
