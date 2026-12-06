#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_samplerless_texture_functions : require
#extension GL_ARB_fragment_shader_interlock : require
#include "raster_shading.glsl"
layout(pixel_interlock_ordered) in;
layout(rgba8,set=2,binding=0) coherent uniform image2D map_live_color;
layout(r32ui,set=2,binding=1) coherent uniform uimage2D map_live_depth;
void main() {
    RasterVertex frag=discrete_fragment(raster_fragment());
    precise vec3 dx=dFdxFine(frag.st), dy=dFdyFine(frag.st);
    uint b=setup_base(frag.si);
    ivec2 at=ivec2(frag.pos.xy);
    ivec4 rgba=shade_source(frag,b,dx,dy);
    uint z=source_depth(frag);
    bool write_depth=false;
    beginInvocationInterlockARB();
    if(z>=(imageLoad(map_live_depth,at).r&65535u)) {
        uvec4 previous=uvec4(roundEven(clamp(imageLoad(map_live_color,at),vec4(0),vec4(1))*255.0));
        vec4 value=color(frag,native_shaded(frag,b,rgba,previous,false,false));
        bool ct24=(setups[b+3u]&15u)==1u;
        imageStore(map_live_color,at,vec4(value.rgb,ct24?float(previous.a)/255.0:value.a));
        // FB_ONLY commits RGB on both alpha outcomes.
        if(uint(rgba.a)>=(setups[b+8u]&255u)) {
            imageStore(map_live_depth,at,uvec4(z,0u,0u,0u));
            write_depth=true;
        }
    }
    endInvocationInterlockARB();
    if(!write_depth) discard;
    gl_FragDepth=sample_depth(z);
}
