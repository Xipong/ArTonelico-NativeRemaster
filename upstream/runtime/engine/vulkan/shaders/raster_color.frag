#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#include "raster_shading.glsl"
layout(location=0) out vec4 result_color;
#ifdef AT1_INTEGER_DEPTH
layout(location=1) out uint integer_depth;
#endif
void main() {
    RasterVertex frag=discrete_fragment(raster_fragment());
    Shaded shaded=shade(frag);
    result_color=color(frag,shaded);
#if defined(AT1_INTEGER_DEPTH) || defined(AT1_WRITE_D32)
    uint z=source_depth(frag);
#endif
#if defined(AT1_INTEGER_DEPTH) && defined(AT1_WRITE_D32)
    if(raster.fused_afail!=0u && raster.hardware_z==0u && shaded.keep_depth)
        z=texelFetch(dst_depth,ivec2(frag.pos.xy),0).r;
#endif
#ifdef AT1_INTEGER_DEPTH
    integer_depth=z;
#endif
#ifdef AT1_WRITE_D32
    gl_FragDepth=sample_depth(z);
#endif
}
