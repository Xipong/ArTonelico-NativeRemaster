#ifndef AT1_WORLD_POSE_GLSL
#define AT1_WORLD_POSE_GLSL
// Native host pose ABI. Preserve the source matrix multiply/add ordering
// and packed integer rounding, including signed zero and denormal handling.
struct WorldView {
    vec4 rect;
    mat4 model;
    mat4 billboard;
    vec4 xy_kind;
    vec4 tint;
    vec4 uv_transform;
    vec3 parameters;
    uint metadata_words;
    uvec4 floor_info;
};
struct WorldCamera { mat4 view; mat4 projection; };
WorldView world_view;
WorldCamera world_camera;

float model_number(uint raw) {
    uint magnitude=min(raw&0x7fffffffu,0x7f7fffffu);
    return uintBitsToFloat((raw&0x80000000u)|(magnitude>=0x00800000u?magnitude:0u));
}

float model_normalize(float value) {return model_number(floatBitsToUint(value));}

vec4 model_product(mat4 matrix, vec4 value) {
    precise vec4 sum=matrix[0]*value.x;
    sum=sum+matrix[1]*value.y;
    sum=sum+matrix[2]*value.z;
    sum=sum+matrix[3]*value.w;
    return sum;
}

vec3 model_product3(mat3 matrix, vec3 value) {
    precise vec3 sum=matrix[0]*value.x;
    sum=sum+matrix[1]*value.y;
    sum=sum+matrix[2]*value.z;
    return sum;
}

mat4 model_compose(mat4 a, mat4 b) {
    return mat4(model_product(a,b[0]),model_product(a,b[1]),
                  model_product(a,b[2]),model_product(a,b[3]));
}

float model_reciprocal(float value) {
    if(value==0.0) {return uintBitsToFloat(0x7f7fffffu|(floatBitsToUint(value)&0x80000000u));}
    return 1.0/value;
}

uint model_fixed(float value, uint fraction) {
    uint bits=floatBitsToUint(value);uint exponent=(bits>>23u)&255u;
    uint scaled=exponent+fraction;
    if(exponent==0u || scaled<127u) {return 0u;}
    if(scaled>=158u) {return 2147483647u+(bits>>31u);}
    uint significand=(bits&8388607u)|8388608u;
    uint whole=0u;
    if(scaled>=150u) {whole=significand<<(scaled-150u);}
    else {whole=significand>>(150u-scaled);}
    return ((bits&2147483648u)!=0u?0u-whole:whole);
}

vec4 model_color(vec4 value) {
    // PACKED RGBA selects the low byte of the source's truncating conversion.
    uvec4 packed_color=uvec4(model_fixed(value.x,0u),model_fixed(value.y,0u),model_fixed(value.z,0u),model_fixed(value.w,0u));
    return vec4(packed_color&uvec4(255u))/255.0;
}

vec2 world_aperture(vec2 value) {
    precise vec2 xy=value;
    precise float center=world_view.rect.x*0.5;
    if (world_view.rect.w!=1.0) { xy.x=fma(xy.x-center,world_view.rect.w,center); }
    return xy;
}

#endif
