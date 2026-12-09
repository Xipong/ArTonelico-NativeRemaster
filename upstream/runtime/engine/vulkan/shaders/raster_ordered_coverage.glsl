#define AT1_COVERED_FIELD
#include "raster_shading.glsl"
layout(input_attachment_index=0,set=2,binding=6) uniform usubpassInput current_integer_depth;
layout(location=0) out uint raw_depth;
layout(location=1) out vec4 result_color;
layout(depth_less) out float gl_FragDepth;
void main() {
    RasterVertex frag=raster_fragment();
    bool floating=raster.hardware_z!=0u;
#ifdef AT1_COVERED_REPEAT
    const bool strict=false;
#else
    uint b=setup_base(frag.si);
    precise vec3 dx=dFdxFine(frag.st), dy=dFdyFine(frag.st);
    bool strict=((setups[b+7u]>>8u)&3u)==3u;
#endif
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
#ifdef AT1_COVERED_REPEAT
    ivec4 rgba=repeat_modulate_source(frag);
    bool accepted=uint(rgba.a)>=(setups[8]&255u);
    precise float weight=float(rgba.a)/128.0;
    precise vec3 rgb=vec3(rgba.rgb)/255.0;
    rgb*=weight;
    result_color=vec4(rgb,weight);
    bool neutral=rgba.a==0;
#else
    ivec4 rgba=source_rgba(frag,b,dx,dy,false,true);
    bool accepted=alpha_passes(uint(rgba.a),b);
    PcSource blended=pc_source_blend(rgba,b);
    result_color=pc_material_color(blended);
    bool neutral=blended.weight==0.0 && raster.pc_premultiply==1u;
#endif
    if(!accepted) {
        if(neutral) discard;
        // Ordinary GEQUAL needs the input attachment only on alpha failure.
        if(!floating && !strict) {
            previous=subpassLoad(current_integer_depth).x;
            if(z<previous) discard;
        }
        z=previous;
    }
    raw_depth=z;
    gl_FragDepth=floating ? clamp(uintBitsToFloat(z),0.0,1.0) : sample_depth(z);
}
