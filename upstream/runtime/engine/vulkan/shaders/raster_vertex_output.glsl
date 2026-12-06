#include "raster_varyings.glsl"
invariant gl_Position;
layout(location=0) noperspective out vec4 raster_col;
layout(location=1) noperspective out vec3 raster_st;
layout(location=2) noperspective out float raster_fog;
layout(location=3) flat out uint raster_si;
layout(location=4) noperspective out float raster_depth_delta;
#ifndef AT1_COVERED_FIELD
layout(location=5) flat out uint raster_field_index;
#endif
layout(location=7) flat out uint raster_world_depth_origin_plus_one;
layout(location=8) flat out vec4 raster_world_uv_bounds;
#ifndef AT1_COVERED_FIELD
layout(location=9) flat out vec4 raster_line_xy;
layout(location=10) flat out vec4 raster_line_st0;
layout(location=11) flat out vec4 raster_line_st1;
layout(location=12) flat out vec4 raster_line_color0;
layout(location=13) flat out vec4 raster_line_color1;
layout(location=14) flat out vec4 raster_line_info;
#endif
void emit_raster_vertex(RasterVertex v) {
    // All geometry uses a positive-height Vulkan viewport. Convert the
    // canonical clip Y once at the output boundary.
    gl_Position=vec4(v.pos.x,-v.pos.y,v.pos.zw);
    gl_PointSize=1.0;
    raster_col=v.col; raster_st=v.st; raster_fog=v.fog; raster_si=v.si;
    raster_depth_delta=v.depth_delta;
#ifndef AT1_COVERED_FIELD
    raster_field_index=v.field_index;
#endif
    raster_world_depth_origin_plus_one=v.world_depth_origin_plus_one;
    raster_world_uv_bounds=v.world_uv_bounds;
    #ifndef AT1_COVERED_FIELD
    raster_line_xy=v.line_xy; raster_line_st0=v.line_st0; raster_line_st1=v.line_st1;
    raster_line_color0=v.line_color0; raster_line_color1=v.line_color1; raster_line_info=v.line_info;
#endif
}
