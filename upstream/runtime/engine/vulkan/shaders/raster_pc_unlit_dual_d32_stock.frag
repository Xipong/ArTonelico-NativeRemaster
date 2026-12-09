#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#define AT1_STOCK_LEVEL_ZERO true
#define AT1_STOCK_MODEL_TRIANGLES
#include "raster_shading.glsl"
layout(depth_less) out float gl_FragDepth;
layout(location=0,index=0) out vec4 result_color;
layout(location=0,index=1) out vec4 result_weight;
void main() {
    RasterVertex frag=raster_fragment();
    PcSource source=pc_material_source(frag);
    result_color=pc_material_color(source);
    result_weight=vec4(source.weight);
    gl_FragDepth=pc_world_depth(frag);
}
