#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#include "raster_shading.glsl"
#ifdef AT1_WRITE_D32
layout(depth_less) out float gl_FragDepth;
#endif
#ifdef AT1_DUAL_SOURCE
layout(location=0,index=0) out vec4 result_color;
layout(location=0,index=1) out vec4 result_weight;
#else
layout(location=0) out vec4 result_color;
#endif
void main() {
#ifdef AT1_STOCK_MODEL_TRIANGLES
    RasterVertex frag=raster_fragment();
#else
    RasterVertex frag=discrete_fragment(raster_fragment());
#endif
    uint b=setup_base(frag.si);
    PcSource source=pc_material_source(frag,b);
    result_color=pc_material_color(source);
#ifdef AT1_DUAL_SOURCE
    result_weight=vec4(source.weight);
#endif
#ifdef AT1_WRITE_D32
    gl_FragDepth=pc_world_depth(frag,b);
#endif
    // Discard missed point and line samples after the last setup read.
    // Lavapipe 25.2 can dereference a null descriptor after an early discard.
    if (frag.line_info.x<0.0) { discard; }
}
