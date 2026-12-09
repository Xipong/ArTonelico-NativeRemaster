#ifndef AT1_RASTER_PARAMETERS_GLSL
#define AT1_RASTER_PARAMETERS_GLSL
// Native immutable per-material push-constant ABI: sixteen uint32 words.
layout(push_constant) uniform RasterParameters {
    uint alpha_only;
    uint pabe_pass;
    uint pc_scene_rgba8;
    uint bmode;
    uint bfac;
    uint binv;
    uint rnd;
    uint depth_only;
    uint fused_afail;
    uint hardware_z;
    uint pc_material; // 1 for PC shading, 2 for ordinary source D32, 3 for its flat repeat material
    uint pc_coverage;
    uint pc_exact_texel_filter;
    uint pc_premultiply;
    uint pc_factor_alpha; // stored opacity (0), blend weight (1), or unit coverage for RGB replacement (2)
    uint world_path;
} raster;
#endif
