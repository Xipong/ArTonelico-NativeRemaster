#include "raster_varyings.glsl"
layout(location=0) noperspective in vec4 raster_col;
layout(location=1) noperspective in vec3 raster_st;
layout(location=2) noperspective in float raster_fog;
layout(location=3) flat in uint raster_si;
layout(location=4) noperspective in float raster_depth_delta;
#if !defined(AT1_COVERED_FIELD) && !defined(AT1_STOCK_MODEL_TRIANGLES)
layout(location=5) flat in uint raster_field_index;
#endif
layout(location=7) flat in uint raster_world_depth_origin_plus_one;
layout(location=8) flat in vec4 raster_world_uv_bounds;
#if !defined(AT1_COVERED_FIELD) && !defined(AT1_STOCK_MODEL_TRIANGLES)
layout(location=9) flat in vec4 raster_line_xy;
layout(location=10) flat in vec4 raster_line_st0;
layout(location=11) flat in vec4 raster_line_st1;
layout(location=12) flat in vec4 raster_line_color0;
layout(location=13) flat in vec4 raster_line_color1;
layout(location=14) flat in vec4 raster_line_info;
#endif
RasterVertex raster_fragment() {
    return RasterVertex(gl_FragCoord,raster_col,raster_st,raster_fog,raster_si,
        raster_depth_delta,
#if defined(AT1_COVERED_FIELD) || defined(AT1_STOCK_MODEL_TRIANGLES)
        0u,raster_world_depth_origin_plus_one,raster_world_uv_bounds,
        vec4(0),vec4(0),vec4(0),vec4(0),vec4(0),vec4(0)
#else
        raster_field_index,raster_world_depth_origin_plus_one,raster_world_uv_bounds,
        raster_line_xy,raster_line_st0,raster_line_st1,raster_line_color0,raster_line_color1,raster_line_info
#endif
    );
}
