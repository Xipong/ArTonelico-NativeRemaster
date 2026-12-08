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
    bool floating=raster.hardware_z!=0u;
    bool strict=((setups[b+7u]>>8u)&3u)==3u;
    // Both the billboard and triangle admissions require a Z16 owner and
    // setup. The integer render target accepts the authored value directly.
    uint z=world_triangle_depth(frag,65535u);
    float depth=sample_depth(z);
    if (floating) z=floatBitsToUint(depth);
    uint previous=0u;
    if(floating || strict) {
        previous=subpassLoad(current_integer_depth).x;
        if(floating) {
            float old_depth=uintBitsToFloat(previous);
            if(depth<old_depth || (strict && depth==old_depth)) discard;
        } else if(z<=previous) discard;
    }

    // Both depth representations use the same authored texture, alpha gate
    // and blend. Keep the sampler at a single call site in the raster stage.
    ivec4 rgba=source_rgba(frag,b,dx,dy,false,true);
    bool accepted=pc_coverage(uint(rgba.a),b);
    PcSource blended=pc_source_blend(rgba,b);
    if(!accepted) {
        if(blended.weight==0.0 && raster.pc_premultiply==1u) discard;
        // Ordinary GEQUAL needs the input attachment only on alpha failure.
        if(!floating && !strict) {
            previous=subpassLoad(current_integer_depth).x;
            if(z<previous) discard;
        }
        z=previous;
    }
    result_color=pc_material_color(blended);
    raw_depth=z;
    gl_FragDepth=floating ? clamp(uintBitsToFloat(z),0.0,1.0) : sample_depth(z);
}
