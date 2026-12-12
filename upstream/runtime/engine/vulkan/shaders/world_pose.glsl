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
    uint source_count;
    uvec4 floor_info;
};
struct WorldCamera {
    mat4 view;
    mat4 projection;
    mat4 identity_chart;
    mat3x4 projected_axes;
    uvec4 chart_flags;
};
WorldView world_view;
WorldCamera world_camera;
const uint WORLD_PACKED_CHART_BIT=512u;
const uint WORLD_MODEL_AXES_BIT=1024u;
const uint WORLD_MODEL_IDENTITY_BIT=2048u;
const uint WORLD_BILLBOARD_AXES_BIT=4096u;
const uint CAMERA_WORLD_CHART_BIT=1u;
const uint CAMERA_BILLBOARD_CHART_BIT=2u;
const uint CAMERA_ALTERNATE_AXES_BIT=4u;
bool world_has_packed_chart() { return (uint(world_view.xy_kind.z)&WORLD_PACKED_CHART_BIT)!=0u; }
// Both unlit entries use the exact sampled chart. Rigid parts with no
// object-specific product already have it in their shared model block.
mat4 world_unlit_chart(mat4 camera) {
    return world_has_packed_chart() ? world_view.billboard : camera;
}
bool world_shared_model_axes() {
    return (world_camera.chart_flags.x&CAMERA_WORLD_CHART_BIT)!=0u &&
        (uint(world_view.xy_kind.z)&WORLD_MODEL_AXES_BIT)!=0u && world_view.floor_info.y==0u;
}
bool world_shared_identity() {
    return world_shared_model_axes() && (uint(world_view.xy_kind.z)&WORLD_MODEL_IDENTITY_BIT)!=0u;
}
bool world_shared_billboard_axes() {
    return (world_camera.chart_flags.x&CAMERA_BILLBOARD_CHART_BIT)!=0u &&
        ((world_camera.chart_flags.x&CAMERA_ALTERNATE_AXES_BIT)!=0u ||
         (uint(world_view.xy_kind.z)&WORLD_BILLBOARD_AXES_BIT)!=0u);
}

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

// Both the direct/indirect vertices and indirect culler consume the same
// rounded coefficients. Partial charts retain the exact two anchor products.
mat4 world_billboard_chart() {
    if(world_has_packed_chart()) return world_view.billboard;
    precise vec4 camera_anchor=model_product(world_camera.view,world_view.billboard[3]);
    if(world_shared_billboard_axes())
        return mat4(world_camera.projected_axes[0],world_camera.projected_axes[1],world_camera.projected_axes[2],
                    model_product(world_camera.projection,camera_anchor));
    precise mat4 basis=mat4(world_view.billboard[0],world_view.billboard[1],world_view.billboard[2],camera_anchor);
    return model_compose(world_camera.projection,basis);
}
mat4 world_field_projection() {
    if(world_has_packed_chart()) return world_view.billboard;
    if((uint(world_view.xy_kind.z)&1u)==0u) return world_billboard_chart();
    if(world_view.floor_info.y!=0u) return model_compose(world_camera.projection,world_camera.view);
    if(world_shared_model_axes()) {
        if(world_shared_identity()) return world_camera.identity_chart;
        precise vec4 anchor=model_product(world_camera.view,world_view.model[3]);
        return mat4(world_camera.identity_chart[0],world_camera.identity_chart[1],world_camera.identity_chart[2],
                    model_product(world_camera.projection,anchor));
    }
    return model_compose(world_camera.projection,model_compose(world_camera.view,world_view.model));
}

float model_reciprocal(float value) {
    if(value==0.0) {return uintBitsToFloat(0x7f7fffffu|(floatBitsToUint(value)&0x80000000u));}
    return 1.0/value;
}

uint model_fixed(float value, uint fraction) {
    uint bits=floatBitsToUint(value);
    // Compare the binary exponent before scaling. This includes infinities and
    // signed NaNs, for which an out-of-range float-to-int conversion is undefined.
    bool saturate=(bits&0x7fffffffu)>=((158u-fraction)<<23u);
    float bounded=mix(value,0.0,saturate);
    // The remaining binary32 value times 2^fraction is representable and
    // strictly between the signed limits. Conversion truncates toward zero.
    uint truncated=uint(int(bounded*float(1u<<fraction)));
    return mix(truncated,0x7fffffffu+(bits>>31u),saturate);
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
