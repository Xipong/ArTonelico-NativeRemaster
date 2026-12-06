#ifndef AT1_RASTER_VARYINGS_GLSL
#define AT1_RASTER_VARYINGS_GLSL
// Shared raster interface for the generic Screen and World programs.
// Locations, interpolation and precision are the native material ABI.
struct RasterVertex {
    vec4 pos;
    vec4 col;
    vec3 st;
    float fog;
    uint si;
    float depth_delta;
    uint field_index;
    uint world_depth_origin_plus_one;
    vec4 world_uv_bounds;
    vec4 line_xy;
    vec4 line_st0;
    vec4 line_st1;
    vec4 line_color0;
    vec4 line_color1;
    vec4 line_info;
};
#endif
