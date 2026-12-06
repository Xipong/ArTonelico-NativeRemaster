#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#define AT1_STOCK_LEVEL_ZERO true
#define AT1_COVERED_FIELD
#include "raster_shading.glsl"
layout(input_attachment_index=0,set=2,binding=6) uniform usubpassInput current_integer_depth;
layout(location=0) out uint raw_depth;
layout(location=1) out vec4 result_color;
layout(depth_less) out float gl_FragDepth;
void main() {
    RasterVertex frag=raster_fragment();
    uint b=setup_base(frag.si);
    precise vec3 dx=dFdxFine(frag.st), dy=dFdyFine(frag.st);
    if(raster.hardware_z!=0u) {
        uint previous=subpassLoad(current_integer_depth).x;
        float old_z=uintBitsToFloat(previous);
        float z=pc_world_depth(frag);
        uint test=(setups[b+7u]>>8u)&3u;
        if(z<old_z || (test==3u && z==old_z)) discard;
        ivec4 rgb=source_rgba(frag,b,dx,dy,false,true);
        bool accepted=pc_coverage(uint(rgb.a),b);
        PcSource blended=pc_source_blend(rgb,b);
        if(!accepted && blended.weight==0.0 && raster.pc_premultiply==1u) discard;
        raw_depth=accepted?floatBitsToUint(z):previous;
        result_color=pc_material_color(blended);
        gl_FragDepth=clamp(accepted?z:old_z,0.0,1.0);
        return;
    }
    uint z=uint(pc_world_depth(frag)*16777216.0);
    bool strict=((setups[b+7u]>>8u)&3u)==3u;
    uint previous=0u;
    if(strict) { previous=subpassLoad(current_integer_depth).x; if(z<=previous) discard; }
    ivec4 rgb=source_rgba(frag,b,dx,dy,false,true);
    PcSource blended=pc_source_blend(rgb,b);
    result_color=pc_material_color(blended);
    if(pc_coverage(uint(rgb.a),b)) { raw_depth=z; gl_FragDepth=sample_depth(z); return; }
    if(blended.weight==0.0 && raster.pc_premultiply==1u) discard;
    if(!strict) { previous=subpassLoad(current_integer_depth).x; if(z<previous) discard; }
    raw_depth=previous;
    gl_FragDepth=sample_depth(previous);
}
